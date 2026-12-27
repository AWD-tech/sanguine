// Included by dj_engine.c. AudioTrackBuf owns the PCM and the analysis. A
// duplicate shares both but has its own mask, fades and transport position.
static AudioTrackBuf *stem_owner(AudioTrackBuf *tb) {
    return tb && tb->owner ? tb->owner : tb;
}

static void sync_stems(Deck *d) {
    AudioTrackBuf *tb = stem_owner(d->active);
    atomic_store_explicit(&d->a_stem_status, tb ? tb->stem_status : 0, memory_order_relaxed);
    atomic_store_explicit(&d->a_stem_mask, d->fx.stem_mask, memory_order_relaxed);
}

int dj_stem_status(int di) {
    return (unsigned)di<2 ? atomic_load(&G.decks[di].a_stem_status) : 0;
}

int dj_stem_mask(int di) {
    return (unsigned)di<2 ? atomic_load(&G.decks[di].a_stem_mask) : 0;
}

static bool stem_in_use(AudioTrackBuf *tb) {
    return stem_owner(G.decks[0].active)==tb || stem_owner(G.decks[1].active)==tb;
}

static int stem_progress(void *ptr, int status) {
    AudioTrackBuf *tb=ptr;
    pthread_mutex_lock(&G.audio_mu);
    bool active=stem_in_use(tb);
    tb->stem_status=status;
    for (int i=0; i<2; i++) sync_stems(&G.decks[i]);
    pthread_mutex_unlock(&G.audio_mu);
    return active;
}

static void prepare_stems(void *ptr) {
    AudioTrackBuf *tb=ptr;
    float *parts[3]={0};
    int status=0;
    if (stem_progress(tb,STEM_STARTING)) {
        for (int i=0; i<3; i++) parts[i]=calloc(2*tb->frames,sizeof(float));
        status=parts[0] && parts[1] && parts[2] ?
            dj_separate_pcm(tb->pcm,tb->frames,parts,stem_progress,tb) : STEM_MEMORY;
    }
    pthread_mutex_lock(&G.audio_mu);
    if (!stem_in_use(tb)) status=0;
    if (status==100) memcpy(tb->parts,parts,sizeof parts);
    tb->stem_status=status;
    for (int i=0; i<2; i++) sync_stems(&G.decks[i]);
    pthread_mutex_unlock(&G.audio_mu);
    if (status!=100) for (int i=0; i<3; i++) free(parts[i]);
    track_buf_release(tb);
}

static dispatch_queue_t stem_queue;
static void init_stem_queue(void) {
    stem_queue=dispatch_queue_create("dev.blood.sanguine.stems",
        dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL,QOS_CLASS_UTILITY,0));
}

// 0 prepare, 1–4 toggle Vocal/Melody/Bass/Drums, 5–7 shortcuts.
void dj_stem_action(int di, int action) {
    if ((unsigned)di>=2 || (unsigned)action>7) return;
    static pthread_once_t once=PTHREAD_ONCE_INIT;
    pthread_once(&once,init_stem_queue);
    Deck *d=&G.decks[di];
    pthread_mutex_lock(&G.audio_mu);
    AudioTrackBuf *tb=stem_owner(d->active);
    bool enqueue=false;
    if (tb && !d->loading && !d->buffering) {
        if (!action && tb->stem_status<=0) {
            // Bound resident PCM for a set with two decks and undo history.
            if (tb->frames>DJ_SAMPLE_RATE*60*8) tb->stem_status=STEM_LENGTH;
            else {
                tb->stem_status=STEM_QUEUED;
                track_buf_retain(tb);
                enqueue=true;
            }
        } else if (action && tb->stem_status==100) {
            if (action<=4) d->fx.stem_mask ^= 1<<(action-1);
            else {
                int preset=action==5 ? 14 : action==6 ? 1 : 0;
                d->fx.stem_mask=d->fx.stem_mask==preset ? 0 : preset;
            }
        }
        for (int i=0; i<2; i++) sync_stems(&G.decks[i]);
    }
    pthread_mutex_unlock(&G.audio_mu);
    if (enqueue) dispatch_async_f(stem_queue,tb,prepare_stems);
}

// Smooth each mute once per output frame, including overlapping WSOLA grains.
static inline void fade_stems(Deck *d) {
    for (int i=0; i<4; i++) {
        float target=(d->fx.stem_mask>>i)&1;
        float *gain=&d->fx.stem_mute[i];
        *gain+=fminf(1.f/240,fmaxf(-1.f/240,target-*gain));
    }
}

static inline void sample_mix(const Deck *d, const AudioTrackBuf *tb, double pos, float *l, float *r) {
    sample_hermite_stereo(tb->pcm,tb->frames,pos,l,r);
    if (!tb->parts[0]) return;
    const float *muted=d->fx.stem_mute;
    // Melody = original - vocal - bass - drums. All-on uses original PCM.
    *l*=1-muted[1];
    *r*=1-muted[1];
    const int slot[3]={0,2,3};
    for (int i=0; i<3; i++) {
        float gain=muted[1]-muted[slot[i]];
        if (gain==0) continue;
        float a,b;
        sample_hermite_stereo(tb->parts[i],tb->frames,pos,&a,&b);
        *l+=gain*a;
        *r+=gain*b;
    }
}
