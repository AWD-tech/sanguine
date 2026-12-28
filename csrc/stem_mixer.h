// Included by dj_engine.c. AudioTrackBuf owns the PCM and the analysis. A
// duplicate shares both but has its own mask, fades and transport position.
static float mix_balance[2][4];

static AudioTrackBuf *stem_owner(AudioTrackBuf *tb) {
    return tb && tb->owner ? tb->owner : tb;
}

static void sync_stems(Deck *d) {
    AudioTrackBuf *tb = stem_owner(d->active);
    atomic_store_explicit(&d->a_stem_status, tb ? tb->stem_status : 0, memory_order_relaxed);
    atomic_store_explicit(&d->a_stem_mask, d->fx.stem_mask, memory_order_relaxed);
}

int dj_stem_status(int di) {
    return (unsigned)di<DJ_DECKS ? atomic_load(&G.decks[di].a_stem_status) : 0;
}

int dj_stem_mask(int di) {
    return (unsigned)di<DJ_DECKS ? atomic_load(&G.decks[di].a_stem_mask) : 0;
}

static bool stem_in_use(AudioTrackBuf *tb) {
    for (int di=0; di<DJ_DECKS; di++) if (stem_owner(G.decks[di].active)==tb) return true;
    return false;
}

static int stem_progress(void *ptr, int status) {
    AudioTrackBuf *tb=ptr;
    pthread_mutex_lock(&G.audio_mu);
    bool active=stem_in_use(tb);
    tb->stem_status=status;
    for (int i=0; i<DJ_DECKS; i++) sync_stems(&G.decks[i]);
    pthread_mutex_unlock(&G.audio_mu);
    return active;
}

static _Atomic bool auto_prepare_stems;

void dj_fx_auto_stems(int enabled) { atomic_store(&auto_prepare_stems,!!enabled); }
int dj_fx_auto_enabled(void) { return atomic_load(&auto_prepare_stems); }

// Compute source power off the audio thread once for both waveform scales.
// Energy weights approximate each mute combination without 16 PCM copies.
static float (*stem_analyze(AudioTrackBuf *tb,float **parts))[4] {
    float (*envelope)[4]=calloc(DJ_WAVE_BINS,sizeof *envelope);
    if (!envelope) return NULL;
    for(int b=0;b<DJ_WAVE_BINS;b++) {
        uint64_t from=b*tb->frames/DJ_WAVE_BINS, to=(b+1)*tb->frames/DJ_WAVE_BINS;
        if (to==from) ++to;
        for(uint64_t i=from*2; i<to*2; ++i) {
            float voice=parts[0][i], bass=parts[1][i], drums=parts[2][i];
            float melody=tb->pcm[i]-voice-bass-drums;
            envelope[b][0]+=voice*voice;
            envelope[b][1]+=melody*melody;
            envelope[b][2]+=bass*bass;
            envelope[b][3]+=drums*drums;
        }
    }
    return envelope;
}

static float stem_wave_level(AudioTrackBuf *track,int mask,int bin,uint8_t *r,uint8_t *g,uint8_t *b) {
    AudioTrackBuf *tb=stem_owner(track);
    if (!mask || !atomic_load_explicit(&tb->stem_wave_ready,memory_order_acquire)) return 1;
    float *energy=tb->stem_envelope[bin];
    static const uint8_t rgb[][3]={{255,103,133},{254,174,70},{46,167,255},{245,225,70}};
    float rr=0,gg=0,bb=0,active=0,total=0;
    for(int i=0;i<4;i++){
        total+=energy[i];
        if(mask&(1<<i))continue;
        active+=energy[i];
        rr+=rgb[i][0]*energy[i];gg+=rgb[i][1]*energy[i];bb+=rgb[i][2]*energy[i];
    }
    if (active<=1e-12f) { *r=57; *g=63; *b=76; return 0; }
    *r=fminf(255,rr/active); *g=fminf(255,gg/active); *b=fminf(255,bb/active);
    return sqrtf(active/total);
}

// A slow model fetch must not hold on to every track a DJ browses through.
// Keep one pending job per distinct, still-loaded track across all decks.
static AudioTrackBuf *pending_stems[DJ_DECKS];
static int pending_stem_count;

static void prepare_stems(void *unused) {
    (void)unused;
    pthread_mutex_lock(&G.audio_mu);
    if (!pending_stem_count) { pthread_mutex_unlock(&G.audio_mu); return; }
    AudioTrackBuf *tb=pending_stems[0];
    --pending_stem_count;
    memmove(pending_stems,pending_stems+1,pending_stem_count*sizeof *pending_stems);
    pthread_mutex_unlock(&G.audio_mu);
    float *parts[3]={0};
    int status=0;
    bool cached=false;
    float (*envelope)[4]=NULL;
    if (stem_progress(tb,STEM_STARTING)) {
        for (int i=0; i<3; i++) parts[i]=calloc(2*tb->frames,sizeof(float));
        if (!parts[0] || !parts[1] || !parts[2]) status=STEM_MEMORY;
        else {
            cached=!tb->stem_remote && dj_stem_cache_load(tb->pcm,tb->frames,parts,tb->stem_quality);
            status=cached ? 100 : tb->stem_cache_only ? 0 : dj_separate_pcm(tb->pcm,tb->frames,parts,stem_progress,tb,tb->stem_quality);
            if (status==100 && stem_progress(tb,99)) {
                envelope=stem_analyze(tb,parts);
                if (!cached && !tb->stem_remote)
                    cached=dj_stem_cache_save(tb->pcm,tb->frames,parts,tb->stem_quality);
            }
        }
    }
    pthread_mutex_lock(&G.audio_mu);
    if (!stem_in_use(tb)) status=0;
    if (status==100) {
        memcpy(tb->parts,parts,sizeof parts);
        tb->stem_cached=cached;
        tb->stem_envelope=envelope;
        atomic_store_explicit(&tb->stem_wave_ready,envelope!=NULL,memory_order_release);
    }
    tb->stem_status=status;
    for (int i=0; i<DJ_DECKS; i++) sync_stems(&G.decks[i]);
    pthread_mutex_unlock(&G.audio_mu);
    if (status!=100) {
        for (int i=0; i<3; i++) free(parts[i]);
        free(envelope);
    }
    track_buf_release(tb);
}

static dispatch_queue_t stem_queue;
static pthread_once_t stem_once=PTHREAD_ONCE_INIT;
static void init_stem_queue(void) {
    stem_queue=dispatch_queue_create("dev.blood.sanguine.stems",
        dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL,QOS_CLASS_UTILITY,0));
}

// Library preparation shares the deck queue so only one model runs at once.
// No track, transport or mixer state is changed by this path.
static float *decode_file_ffmpeg(const char *path,uint64_t *frames);
typedef struct {
    const char *path;
    int quality, status;
    StemProgress progress;
    void *context;
} StemFileJob;

static void prepare_file_stems(void *ptr) {
    StemFileJob *job=ptr;
    if (!job->progress(job->context,STEM_STARTING)) return;
    uint64_t frames=0;
    float *pcm=decode_file_ffmpeg(job->path,&frames);
    if (!pcm || !frames) { free(pcm); job->status=STEM_FILE; return; }
    if (frames>DJ_SAMPLE_RATE*60*8) { free(pcm); job->status=STEM_LENGTH; return; }
    float *parts[3];
    for(int i=0;i<3;i++) parts[i]=calloc(frames*2,sizeof(float));
    if (!parts[0] || !parts[1] || !parts[2]) job->status=STEM_MEMORY;
    else if (dj_stem_cache_load(pcm,frames,parts,job->quality)) job->status=100;
    else if (!dj_stem_cache_has_space(frames)) job->status=STEM_STORAGE;
    else {
        job->status=dj_separate_pcm(pcm,frames,parts,job->progress,job->context,job->quality);
        if (job->status==100 && !dj_stem_cache_save(pcm,frames,parts,job->quality)) job->status=STEM_STORAGE;
    }
    for(int i=0;i<3;i++) free(parts[i]);
    free(pcm);
}

int dj_stem_cache_file(const char *path,int quality,StemProgress progress,void *context) {
    struct stat st;
    if (!path || path[0]!='/' || !progress || stat(path,&st) || !S_ISREG(st.st_mode)) return STEM_FILE;
    StemFileJob job={path,quality,0,progress,context};
    pthread_once(&stem_once,init_stem_queue);
    dispatch_sync_f(stem_queue,&job,prepare_file_stems);
    return job.status;
}

// 0 prepare, 1–4 toggle Vocal/Melody/Bass/Drums, 5–7 shortcuts.
static void stem_action_for(int di,int action,AudioTrackBuf *expected,bool cache_only) {
    if ((unsigned)di>=DJ_DECKS || (unsigned)action>7) return;
    pthread_once(&stem_once,init_stem_queue);
    Deck *d=&G.decks[di];
    pthread_mutex_lock(&G.audio_mu);
    AudioTrackBuf *tb=stem_owner(d->active);
    bool enqueue=false;
    AudioTrackBuf *expired[DJ_DECKS];
    int expired_count=0;
    if (tb && (!expected || tb==expected) && !d->loading && !d->buffering) {
        if (!action && tb->stem_status<=0) {
            // Bound resident PCM for a set with four decks and undo history.
            if (tb->frames>DJ_SAMPLE_RATE*60*8) tb->stem_status=STEM_LENGTH;
            else {
                int kept=0;
                for (int i=0;i<pending_stem_count;i++) {
                    AudioTrackBuf *q=pending_stems[i];
                    if (stem_in_use(q)) pending_stems[kept++]=q;
                    else {
                        q->stem_status=0;
                        expired[expired_count++]=q;
                    }
                }
                // The current track occupies one deck and is not already queued.
                tb->stem_status=STEM_QUEUED;
                tb->stem_cache_only=cache_only;
                tb->stem_quality=dj_stem_quality();
                track_buf_retain(tb);
                pending_stems[kept++]=tb;
                pending_stem_count=kept;
                enqueue=true;
            }
        } else if (action && tb->stem_status==100) {
            if (action<=4) d->fx.stem_mask ^= 1<<(action-1);
            else {
                int preset=action==5 ? 14 : action==6 ? 1 : 0;
                d->fx.stem_mask=d->fx.stem_mask==preset ? 0 : preset;
            }
        }
        for (int i=0; i<DJ_DECKS; i++) sync_stems(&G.decks[i]);
    }
    pthread_mutex_unlock(&G.audio_mu);
    for (int i=0;i<expired_count;i++) track_buf_release(expired[i]);
    if (enqueue) dispatch_async_f(stem_queue,NULL,prepare_stems);
}

void dj_stem_action(int di,int action) {
    stem_action_for(di,action,NULL,false);
}

// Smooth each mute once per output frame, including overlapping WSOLA grains.
static inline void fade_stems(Deck *d) {
    for (int i=0; i<4; i++) {
        int di=(int)(d-G.decks);
        float cross=mix_balance[di/2][i];
        float attenuation=fmaxf(0,(di&1)?-cross:cross);
        float target=(d->fx.stem_mask&(1<<i)) ? 1 :
            1-(1-d->fx.stem_trim[i])*(1-attenuation);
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
