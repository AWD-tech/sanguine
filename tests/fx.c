// Synthetic PCM only. No audio hardware or model download is needed.
#include "../csrc/dj_engine.c"
#include <assert.h>

static AudioTrackBuf *tone(int number) {
    AudioTrackBuf *t=calloc(1,sizeof *t);
    atomic_init(&t->refcount,1);
    t->frames=DJ_SAMPLE_RATE*2;
    t->bpm=120;
    t->camelot_num=number;
    t->camelot_maj=number%2;
    snprintf(t->title,sizeof t->title,"Synthetic signal %d",number);
    t->pcm=calloc(t->frames*2,sizeof(float));
    for(int i=0;i<t->frames;i++) t->pcm[2*i]=t->pcm[2*i+1]=.2*sin(i*2*PI_D*220/DJ_SAMPLE_RATE);
    return t;
}

static void frequency(int semitones) {
    Deck *d=G.decks;
    d->playing=true;
    d->pos=100;
    d->scrub_vel=d->scrub_env=1;
    d->kl_inited=false;
    assert(dj_fx_set(0,FX_SEMITONES,semitones));
    float block[1024]={0};
    AudioBufferList list={.mNumberBuffers=1,.mBuffers={{.mNumberChannels=2,.mDataByteSize=sizeof block,.mData=block}}};
    float last=0;
    int crossings=0;
    for (int n=0;n<100;n++) {
        assert(audio_render_cb(NULL,NULL,NULL,0,512,&list)==noErr);
        for (int j=0;j<512;j++) {
            float x=block[j*2];
            assert(isfinite(x) && fabsf(x)<=1);
            if (last<=0 && x>0 && n>=10) crossings++;
            last=x;
        }
    }
    float hz=crossings*(float)DJ_SAMPLE_RATE/(90*512);
    printf("%+d semitones · %.2f Hz\n",semitones,hz);
    assert(fabs(hz-220*exp2(semitones/12.))<3);
    assert(d->pos==100+51200);
    d->playing=false;
}

static void impulse(int type) {
    Deck *d=&G.decks[3];
    FXRuntime *r=&rack[3];
    fx_clear(r);
    assert(dj_fx_set(3,FX_TYPE,type));
    assert(dj_fx_set(3,FX_DIVISION,0));
    assert(dj_fx_set(3,FX_MIX,100));
    assert(dj_fx_set(3,FX_FEEDBACK,45));
    double tail=0;
    for(int n=-500;n<12000;n++) {
        float l=n==0?.25f:0,rgt=0;
        assert(!fx_route(r,d));
        fx_process(r,d,(FXPair){0},&l,&rgt);
        assert(isfinite(l) && isfinite(rgt));
        if(n>0) tail+=fabsf(l)+fabsf(rgt);
        if(type==FX_DELAY) {
            if (n>=0 && n<1500) assert(fabsf(l)<1e-6);
            if (n==1500) assert(fabsf(l-.25f)<1e-6);
            if (n==3000) assert(rgt>.1f);
        }
    }
    assert(tail>.01);
    assert(dj_fx_set(3,FX_BYPASS,1));
    for(int n=0;n<250;n++) fx_route(r,d);
    float l=.1f,rgt=.25f;
    fx_process(r,d,(FXPair){0},&l,&rgt);
    assert(l==.1f && rgt==.25f);
    // A long bypass must not resurrect the previous audio on resume.
    assert(dj_fx_set(3,FX_BYPASS,0));
    assert(dj_fx_set(3,FX_FEEDBACK,90));
    for(int n=0;n<60000;n++) {
        l=n<4500?0:.95f;
        rgt=-l;
        fx_route(r,d);
        fx_process(r,d,(FXPair){0},&l,&rgt);
        assert(isfinite(l) && isfinite(rgt) && fabsf(l)<=1 && fabsf(rgt)<=1);
        if(n<4500) assert(!l && !rgt);
    }
}

static void stem_tests(void) {
    float *parts[3];
    AudioTrackBuf *t=tone(8);
    size_t bytes=t->frames*2*sizeof(float);
    for(int i=0;i<3;i++) {
        parts[i]=calloc(1,bytes);
        for(int j=0;j<t->frames*2;j++) parts[i][j]=t->pcm[j]*(i+1)*.1f;
    }
    assert(dj_stem_cache_save(t->pcm,t->frames,parts,STEM_STANDARD));
    assert(!dj_stem_cache_exists(t->pcm,t->frames,STEM_ENHANCED));
    assert(!dj_stem_cache_load(t->pcm,t->frames,parts,STEM_FINE_TUNED));
    t->pcm[0]=.1234f;
    assert(!dj_stem_cache_load(t->pcm,t->frames,parts,STEM_STANDARD));
    t->pcm[0]=0;
    assert(dj_stem_cache_load(t->pcm,t->frames,parts,STEM_STANDARD));
    dj_fx_auto_stems(1);
    LoadJob job={.deck_idx=2,.request=G.deck_request[2]};
    assert(publish_track(&job,t,false));
    for(int n=0;n<200 && dj_stem_status(2)!=100;n++) usleep(10000);
    assert(dj_stem_status(2)==100 && t->stem_cached);
    for(int i=0;i<3;i++) {
        assert(!memcmp(t->parts[i],parts[i],bytes));
        free(parts[i]);
    }
    assert(dj_fx_set(2,FX_SCOPE,2));
    FXPair melody=fx_stem_sample(&G.decks[2],t,32.,2);
    assert(fabsf(melody.l-t->pcm[64]*.4f)<1e-6f);
    assert(!dj_fx_set(0,FX_SCOPE,2));
    dj_stem_action(2,2);
    for(int n=0;n<250;n++) fade_stems(&G.decks[2]);
    assert(fx_stem_sample(&G.decks[2],t,32.,2).l==0.f);
    uint8_t r,g,b;
    assert(stem_wave_level(t,15,40,&r,&g,&b)==0);
    float power=stem_wave_level(t,14,40,&r,&g,&b);
    assert(power>.15f && power<.2f && r>g);
    uint8_t a[450*90*4],c[450*90*4];
    assert(dj_render_scroll_wave_rgba(2,4.f,a,sizeof a,450,90));
    dj_stem_action(2,7);
    assert(dj_render_scroll_wave_rgba(2,4.f,c,sizeof c,450,90));
    assert(memcmp(a,c,sizeof a)!=0);
}

static void drained(void *unused) { (void)unused; }

static void repeated_loads(void) {
    // A blocked worker simulates a slow model download. Queued tracks that
    // have been replaced must release their samples without running inference.
    dj_fx_auto_stems(0);
    dispatch_suspend(stem_queue);
    for(int i=0;i<18;i++) {
        int di=i%DJ_DECKS;
        LoadJob job={.deck_idx=di,.request=G.deck_request[di]};
        assert(publish_track(&job,tone(8),false));
        assert(pending_stem_count<=DJ_DECKS);
        assert(dj_stem_status(di)==STEM_QUEUED);
        assert(!dj_fx_get(di,FX_TYPE) && !dj_fx_get(di,FX_SEMITONES));
    }
    dispatch_resume(stem_queue);
    dispatch_sync_f(stem_queue,NULL,drained);
    for(int di=0;di<DJ_DECKS;di++) {
        assert(dj_stem_status(di)==100 && G.decks[di].active->stem_cached);
        assert(!dj_stem_mask(di));
    }
    assert(pending_stem_count==0);
    // Corrupt data never becomes audible or starts a model download on its own.
    char dir[DJ_STR_PATH];
    snprintf(dir,sizeof dir,"%s/Library/Caches/Sanguine/Stems-f87aea86",getenv("HOME"));
    DIR *cache=opendir(dir);
    assert(cache);
    int damaged=0;
    for(struct dirent *e;(e=readdir(cache));) {
        if(!strstr(e->d_name,".stems")) continue;
        int fd=openat(dirfd(cache),e->d_name,O_RDWR);
        assert(fd>=0 && ftruncate(fd,15)==0);
        close(fd);
        ++damaged;
    }
    closedir(cache);
    assert(damaged==1);
    LoadJob again={.deck_idx=0,.request=G.deck_request[0]};
    assert(publish_track(&again,tone(8),false));
    dispatch_sync_f(stem_queue,NULL,drained);
    assert(dj_stem_status(0)==0 && !G.decks[0].active->parts[0]);
}

static int prepare_progress(void *ctx,int status) {
    assert(status==STEM_STARTING);
    ++*(int *)ctx;
    return 1;
}

static void library_prepare(void) {
    char path[DJ_STR_PATH];
    snprintf(path,sizeof path,"%s/local test.wav",getenv("HOME"));
    FILE *f=fopen(path,"wb");
    int16_t data[4096]={0};
    for (int i=0;i<4096;i++) data[i]=(int16_t)(1200*sin(i*.1));
    assert(f && write_wav_header(f,sizeof data));
    assert(fwrite(data,1,sizeof data,f)==sizeof data && !fclose(f));
    uint64_t frames=0;
    float *pcm=decode_file_ffmpeg(path,&frames);
    assert(pcm && frames==2048 && dj_stem_cache_has_space(frames));
    float *parts[3]={pcm,pcm,pcm};
    assert(dj_stem_cache_save(pcm,frames,parts,STEM_ENHANCED));
    free(pcm);
    int calls=0;
    AudioTrackBuf *tracks[DJ_DECKS];
    for(int i=0;i<DJ_DECKS;i++) tracks[i]=G.decks[i].active;
    assert(dj_stem_cache_file(path,STEM_ENHANCED,prepare_progress,&calls)==100);
    assert(calls==1);
    for(int i=0;i<DJ_DECKS;i++) assert(tracks[i]==G.decks[i].active);
}

extern void exercise_panel(void);
int main(void) {
    pthread_mutex_init(&G.audio_mu,NULL);
    pthread_mutex_init(&G.ui_mu,NULL);
    pthread_mutex_init(&G.data_mu,NULL);
    G.crossfader=G.xf_cur=0;
    G.master_cur=G.master_vol=G.master_lim_gain=1;
    for(int i=0;i<DJ_DECKS;i++) {
        Deck *d=&G.decks[i];
        d->gain=d->gain_cur=d->eq_mid=d->eq_low=d->eq_high=1;
        d->key_lock=true;
        iso3_init(&d->iso);
        if(i!=2) d->active=tone(8+i);
    }
    assert(!dj_fx_set(2,FX_TYPE,FX_ECHO));
    assert(!dj_fx_set(0,FX_SYNC,2));
    assert(!dj_fx_set(0,FX_SEMITONES,13));
    assert(dj_fx_set(0,FX_SYNC,1) && dj_fx_get(0,FX_SEMITONES)==-5);
    assert(dj_deck_camelot_num(0)==9);
    assert(dj_fx_set(0,FX_CLOSEST,1) && dj_deck_camelot_num(0)==9);
    G.decks[1].active->camelot_maj=G.decks[0].active->camelot_maj;
    for(int i=1;i<=12;i++) for(int j=1;j<=12;j++) {
        G.decks[0].active->camelot_num=i;
        G.decks[1].active->camelot_num=j;
        assert(dj_fx_set(0,FX_CLOSEST,1));
        int near = dj_deck_camelot_num(0), shift = abs(dj_fx_get(0,FX_SEMITONES));
        assert(near==j || ((near-j+12)%12==1 || (near-j+12)%12==11));
        for(int step=1-shift; step<shift; step++){
            int diff=(shifted_key(i,step)-j+12)%12;
            assert(diff!=0 && diff!=1 && diff!=11);
        }
        assert(dj_fx_set(0,FX_SYNC,1));
        assert(dj_deck_camelot_num(0)==j && abs(dj_fx_get(0,FX_SEMITONES))<=6);
    }
    frequency(0);
    frequency(12);
    frequency(-12);
    frequency(7);
    frequency(-3);
    for(int type=FX_ECHO;type<=FX_FLANGER;type++) impulse(type);
    stem_tests();
    if(getenv("SANGUINE_PANEL_TEST")) exercise_panel();
    repeated_loads();
    library_prepare();
    track_buf_release(undo_load.track);
    for(int i=0;i<DJ_DECKS;i++) {
        track_buf_release(G.decks[i].active);
        track_buf_release(G.decks[i].ui_active);
    }
    puts("PASS tempo-preserving key shift, 144 key matches, four FX, stem routing, cache corruption, auto prep, rapid track changes and waveforms");
}
