// Offline routing and DVS tests. No speaker, microphone or network is used.
#include "../csrc/dj_engine.c"
#include <assert.h>

static void routing(void) {
    assert(dj_cue_mode()==0 && !dj_cue_enabled(-1));
    assert(!dj_route_output(0,2,0,1));
    assert(!dj_route_output(1,2,0,0));
    assert(!dj_route_output(1,2,-1,1));
    assert(!dj_route_output(UINT32_MAX,BoothSplit,0,0));
    atomic_store(&G.recording,true);
    assert(dj_route_output(1,1,0,0)==-1);
    atomic_store(&G.recording,false);
    float out[4]={0};
    dj_cue_toggle(3);
    dj_cue_level(100);
    booth_output(out,0,.3,-.1,.9,-.9);
    assert(out[0]==.3f && out[1]==-.1f);
    booth.mode=BoothPairs;
    assert(booth_channels()==4);
    for(int i=0;i<4000;i++) {
        float l=0,r=0;
        booth_cue(1,.75,.75,&l,&r);
        booth_cue(3,.5,-.25,&l,&r);
        booth_output(out,0,.3,-.1,l,r);
    }
    assert(out[0]==.3f && out[1]==-.1f);
    assert(fabs(out[2]-tanh(.5))<.001 && fabs(out[3]-tanh(-.25))<.001);
    dj_cue_blend(100);
    for(int i=0;i<4000;i++) booth_output(out,0,.3,-.1,0,0);
    assert(fabs(out[2]-tanh(.3))<.001 && fabs(out[3]-tanh(-.1))<.001);
    booth.mode=BoothSplit;
    dj_cue_blend(0);
    for(int i=0;i<4000;i++) booth_output(out,0,.3,-.1,-.5,-.5);
    assert(fabs(out[0]-.1)<.001 && fabs(out[1]-tanh(-.5))<.001);
    dj_cue_level(-5);
    dj_cue_blend(120);
    assert(dj_cue_get_level()==0 && dj_cue_get_blend()==100);
    dj_cue_level(100);
    dj_cue_blend(0);
}

static void render_cue(void) {
    pthread_mutex_init(&G.audio_mu,NULL);
    Deck *deck=&G.decks[3];
    AudioTrackBuf *source=calloc(1,sizeof *source);
    atomic_init(&source->refcount,1);
    source->frames=48000;
    source->pcm=calloc(source->frames*2,sizeof(float));
    for(int i=0;i<source->frames;i++) source->pcm[i*2]=source->pcm[i*2+1]=.3f*sinf(2.f*PI_F*i/96);
    deck->active=source;deck->playing=true;deck->pos=1000;
    deck->eq_low=deck->eq_mid=deck->eq_high=1;
    iso3_init(&deck->iso);
    G.master_vol=G.master_cur=G.master_lim_gain=1;
    // Master fader for deck 4 is fully down. Cue must still play.
    booth.mode=BoothPairs;
    float out[512*4];
    AudioBufferList list={.mNumberBuffers=1,.mBuffers={{4,sizeof out,out}}};
    assert(audio_render_cb(NULL,NULL,NULL,0,513,&list)==kAudio_ParamError);
    for(int i=0;i<4;i++) assert(!audio_render_cb(NULL,NULL,NULL,0,512,&list));
    double level=0;
    for(int i=0;i<512;i++) {
        assert(out[4*i]==0 && out[4*i+1]==0);
        level+=fabs(out[4*i+2])+fabs(out[4*i+3]);
    }
    assert(level>50);
    dj_cue_toggle(3);
    assert(!audio_render_cb(NULL,NULL,NULL,0,512,&list));
    assert(out[2046]==0 && out[2047]==0);
    deck->active=NULL;
    track_buf_release(source);
}

static void timecode(void) {
    float pcm[4096*4]={0};
    int rates[]={44100,48000,96000},carriers[]={1000,1200,2000};
    float speeds[]={-1.35f,-.5f,.5f,1.f,1.35f};
    for(int n=0;n<3;n++) for(int k=0;k<3;k++) for(int j=0;j<5;j++) {
        int rate=rates[n],hz=carriers[k];
        double speed=speeds[j];
        for(int i=0;i<4096;i++) {
            double phase=i*2*PI_D*speed*hz/rate;
            double env=.34+.1*sin(phase*.25);
            pcm[4*i+2]=cos(phase)*env;
            pcm[4*i+3]=sin(phase)*env;
        }
        booth_analyze(3,pcm+2,4096,4,rate,hz);
        assert(fabs(dj_dvs_speed(3)*.0001-speed)<.05);
        booth_analyze(2,pcm+2,4096,4,rate,-hz);
        assert(fabs(dj_dvs_speed(2)*.0001+speed)<.05);
    }
    assert(booth_rate(3,.5)==.5);
    atomic_store(&vinyl.active[3],1);
    booth_check_input();
    assert(booth_rate(3,.5)>1.30);
    atomic_store(&vinyl.lastInput[3],clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-200000000);
    booth_check_input();
    assert(booth_rate(3,.5)==0);
    for(int i=0;i<4096;i++) pcm[4*i+2]=pcm[4*i+3];
    booth_analyze(3,pcm+2,4096,4,48000,1000);
    assert(dj_dvs_speed(3)==0);
    memset(pcm,0,sizeof pcm);
    booth_analyze(3,pcm+2,4096,4,48000,1000);
    assert(dj_dvs_speed(3)==0 && !dj_dvs_level(3));
    booth_shutdown();
    assert(booth_rate(3,.5)==.5);
}

int main(void) {
    routing();
    render_cue();
    timecode();
    puts("PASS independent pre-fader cue, split and multichannel audio, 45 carrier tests, inversion and signal loss");
}
