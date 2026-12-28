// Offline Core Audio callback + a loopback-only OSC receiver, no device required.
#include "../csrc/dj_engine.c"
#include "../csrc/live_osc.h"
#include <assert.h>
#include <poll.h>

static double block(void) {
    float out[1024];
    AudioBufferList list={.mNumberBuffers=1,.mBuffers={{2,sizeof out,out}}};
    assert(!audio_render_cb(NULL,NULL,NULL,0,512,&list));
    double sum=0;
    for (int i=0;i<1024;i++) {
        assert(isfinite(out[i]) && fabsf(out[i])<=1);
        sum+=fabsf(out[i]);
    }
    return sum;
}
static void silence(void) {
    dj_live_transport(0,0,120);
    block();
    assert(block()==0);
}
static void rhythms(void) {
    assert(!block());
    dj_live_init();
    assert(!block());
    for (int i=0;i<LiveLayers;i++) {
        for (int j=0;j<LiveLayers;j++) dj_live_layer(j,i==j,75,1,4);
        dj_live_transport(1,0,120);
        assert(block()>1);
        silence();
    }
    for (int i=0;i<LiveLayers;i++) dj_live_layer(i,1,75,0x1111,4);
    dj_live_transport(1,0,120);
    assert(block()>1);
    for (int i=0;i<94;i++) block();
    LiveSnapshot s;
    dj_live_snapshot(&s);
    assert(s.running && s.source==0 && s.bpm==120 && s.step==8);
    assert(fabs(live.beat-95*512./24000)<1.e-8);
    silence();
}
static void follow(void) {
    AudioTrackBuf *source=calloc(1,sizeof *source);
    source->bpm=120;
    source->frames=5*DJ_SAMPLE_RATE;
    source->sections=(SGSectionMap){.count=2,.frame={12000,108000}};
    source->first_beat_sec=.25;
    Deck *d=&G.decks[3];
    d->active=source; d->pos=13200; d->scrub_vel=1.1; d->playing=true;
    dj_live_transport(1,1,90);
    assert(!live_begin_block()); // Waiting for the pinned deck.
    dj_live_transport(1,-1,90);
    assert(live_begin_block());
    float l=0,r=0;
    live_render(&l,&r);
    LiveSnapshot s;
    dj_live_snapshot(&s);
    assert(s.source==4 && s.section==1 && s.bpm==132 && !live.playing);
    d->pos=36000; // First full beat after cue.
    assert(live_begin_block());
    live_render(&l,&r);
    assert(live.playing && live.lastStep==4);
    d->active=NULL; d->playing=false;
    free(source);
    silence();
}
static void clips(char **argv) {
    assert(!dj_live_decode("relative.wav") && !dj_live_decode(argv[2]));
    LiveClip *one=dj_live_decode(argv[1]), *two=dj_live_decode(argv[1]);
    assert(one && two && two->frames==24000);
    dj_live_replace(0,one);
    dj_live_replace(0,two);
    for (int i=0;i<LiveLayers;i++) dj_live_layer(i,!i,100,0,1);
    dj_live_transport(1,0,120);
    assert(block()>1 && live.lanes[0].clip==two);
    dj_live_replace(0,NULL);
    block();
    assert(!live.lanes[0].clip && !block());
    silence();
}
static void osc(void) {
    assert(live_osc_open("bogus",9000)<0 && live_osc_open("127.0.0.1",65536)<0);
    assert(live_osc_open("0.0.0.0",1)<0 && live_osc_open("255.255.255.255",1)<0);
    int server=socket(AF_INET,SOCK_DGRAM,0);
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    socklen_t n=sizeof addr;
    assert(!bind(server,(struct sockaddr *)&addr,n));
    assert(!getsockname(server,(struct sockaddr *)&addr,&n));
    int fd=live_osc_open("127.0.0.1",ntohs(addr.sin_port));
    assert(fd>=0);
    LiveSnapshot s={.bpm=120,.step=6,.bar=.375,.source=4,.crossfader=-.25,.level=.5,.running=1,.section=3};
    assert(live_osc_send(fd,s));
    struct pollfd p={.fd=server,.events=POLLIN};
    assert(poll(&p,1,1000)==1);
    char data[512]={0};
    ssize_t size=recv(server,data,sizeof data,0);
    assert(size>16 && !strcmp(data,"#bundle") && data[15]==1);
    size_t at=16;
    float expected[]={120,2,.5,4,-.25,.5,1,3};
    for (size_t i=0;i<8;i++) {
        uint32_t len,bits;
        memcpy(&len,data+at,4);
        len=ntohl(len);
        assert(at+4+len<=size && !(len&3));
        assert(!strncmp(data+at+4,"/sanguine/",10));
        at+=4+len;
        assert(!strcmp(data+at-8,",f"));
        memcpy(&bits,data+at-4,4);
        bits=ntohl(bits);
        float value;
        memcpy(&value,&bits,4);
        assert(value==expected[i]);
    }
    assert(at==size);
    close(fd);close(server);
}
static void wav(const char *path,int frames) {
    FILE *f=fopen(path,"wb");
    assert(f && write_wav_header(f,frames*4));
    int16_t pcm[4096];
    for (int i=0;i<4096;i++) pcm[i]=8192;
    while (frames>0) {
        int n=frames>2048?2048:frames;
        assert(fwrite(pcm,4,n,f)==(size_t)n);
        frames-=n;
    }
    assert(!fclose(f));
}
extern void live_ui(void);
int main(int argc,char **argv) {
    assert(argc==3);
    pthread_mutex_init(&G.audio_mu,NULL);
    G.master_vol=G.master_cur=G.master_lim_gain=1;
    rhythms();
    follow();
    wav(argv[1],24000);
    wav(argv[2],DJ_SAMPLE_RATE*30+1);
    clips(argv);
    osc();
    live_ui();
    assert((atomic_load(&live.transport)&1)==0);
    live_shutdown();
    assert(!block());
    pthread_mutex_destroy(&G.audio_mu);
    puts("Live looper timing, layering, file swaps, deck sync and OSC loopback passed");
}
