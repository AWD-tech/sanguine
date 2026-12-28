// Synthetic signals, a private HOME and direct render callbacks. No hardware.
#include "../csrc/dj_engine.c"
#include <assert.h>

static void synthetic(int i) {
    Deck *d=G.decks+i;
    AudioTrackBuf *t=d->active=calloc(1,sizeof *t);
    atomic_init(&t->refcount,1);
    t->frames=8*DJ_SAMPLE_RATE;
    t->generation=1;
    t->bpm=i?128:120;
    t->stem_status=100;
    t->pcm=calloc(t->frames*2,sizeof(float));
    for (int j=0;j<3;j++) t->parts[j]=calloc(t->frames*2,sizeof(float));
    for (int n=0;n<2*t->frames;n++) {
        t->pcm[n]=.8;
        t->parts[0][n]=.1;
        t->parts[1][n]=.2;
        t->parts[2][n]=.3;
    }
}

static void verify_stem(int side,float expected) {
    Deck *d=G.decks+side;
    for (int n=0;n<250;n++) fade_stems(d);
    float l,r;
    sample_mix(d,d->active,8.5,&l,&r);
    assert(fabsf(l-expected)<1e-5 && l==r);
}

void mix_render(void) {
    float data[2048];
    AudioBufferList io={.mNumberBuffers=1,.mBuffers={{.mNumberChannels=2,.mDataByteSize=sizeof data,.mData=data}}};
    assert(audio_render_cb(NULL,NULL,NULL,0,1024,&io)==noErr);
    for (int j=0;j<2048;j++) assert(isfinite(data[j]) && fabsf(data[j])<=1);
}

extern void mix_ui(const char *path);
int main(void) {
    pthread_mutex_init(&G.audio_mu,NULL);
    pthread_mutex_init(&G.ui_mu,NULL);
    pthread_mutex_init(&G.data_mu,NULL);
    G.master_cur=G.master_vol=G.master_lim_gain=1;
    for (int i=0;i<DJ_DECKS;i++) {
        Deck *d=G.decks+i;
        d->gain=d->gain_cur=d->eq_mid=d->eq_low=d->eq_high=1;
        iso3_init(&d->iso);
    }
    synthetic(0); synthetic(1);
    Deck *a=G.decks,*b=G.decks+1;
    dj_mix_levels(0,0,1,1); // Vocals only on right
    dj_mix_levels(0,1,0,.5); // Left melody at half volume
    dj_mix_levels(0,2,1,-1); // Bass only on left
    dj_mix_levels(0,3,2,.5);
    verify_stem(0,.6);
    verify_stem(1,.45);
    dj_stem_action(1,4);
    verify_stem(1,.3);
    for (int j=0;j<4;j++) for (int k=0;k<3;k++) dj_mix_levels(0,j,k,k==1?0:1);
    dj_stem_action(1,4);
    verify_stem(1,.8);

    dj_mix_effect(MIX_ECHO);
    for(int n=0;n<=12000;n++) {
        float l=n?0:1,r=0;
        mix_process(0,a,&l,&r);
        if(n==12000) assert(fabsf(l-.45f)<1e-5 && r==0);
    }
    dj_mix_effect(MIX_SWEEP);
    for(int n=0;n<1024;n++) {
        float l=1,r=.5;
        mix_process(0,a,&l,&r);
        if(n==1023) assert(l<.1 && l>0 && l==r*2);
    }
    dj_mix_effect(MIX_DISSOLVE);
    dj_set_crossfader(-1);
    G.xf_cur=-1;
    a->playing=true;
    assert(dj_mix_begin(0,1,1,1)==2);
    assert(dj_mix_begin(0,1,1,0)==1);
    for(int i=0;i<45;i++) mix_render();
    assert(a->playing && b->playing && fabsf(dj_mix_position())<.05);
    assert(fabs(120*(1+a->pitch)-128*(1+b->pitch))<.01);
    for(int i=0;i<48;i++) mix_render();
    assert(!a->playing && b->playing && !mix_fade.active && dj_mix_position()==1);
    assert(a->pitch==0 && b->pitch==0);
    b->pos=b->active->frames-DJ_SAMPLE_RATE;
    assert(dj_mix_begin(1,1,0,1)==1);
    mix_render();
    dj_set_crossfader(.23);
    mix_render();
    assert(!mix_fade.active && dj_mix_position()==.23f);
    a->playing=b->playing=false;
    G.decks[2].playing=true;
    assert(!dj_mix_play(0,1));
    G.decks[2].playing=false;
    assert(!dj_mix_play(0,999));
    LoadJob stale={.deck_idx=0,.automix=true,.takeover=mix_takeover};
    dj_mix_stop();
    AudioTrackBuf *unwanted=calloc(1,sizeof *unwanted);
    atomic_init(&unwanted->refcount,1);
    assert(!publish_track(&stale,unwanted,false));
    assert(a->active && a->active->frames==DJ_SAMPLE_RATE*8);
    puts("PASS stems, echo, sweep, tempo matching, takeover and stale-load rejection");

    char file[DJ_STR_PATH];
    snprintf(file,sizeof file,"%s/Queue Test.wav",getenv("HOME"));
    FILE *f=fopen(file,"wb");
    int16_t pcm[4800]={0};
    for(int i=0;i<4800;i++) pcm[i]=2000*sin(i*.07);
    assert(f && write_wav_header(f,60*sizeof pcm));
    for(int n=0;n<60;n++) assert(fwrite(pcm,1,sizeof pcm,f)==sizeof pcm);
    fclose(f);
    mix_ui(file);
}
