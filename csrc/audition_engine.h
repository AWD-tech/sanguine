// The library preview is independent of every deck. The renderer only sees
// immutable PCM under the existing audio lock. Decode and release run off it.
#include "audition.h"
static struct {
    float *pcm;
    uint64_t frames, cursor;
    _Atomic uint64_t ticket;
    bool playing;
} audition;

uint64_t dj_audition_clear(void) {
    pthread_mutex_lock(&G.audio_mu);
    uint64_t ticket=atomic_fetch_add(&audition.ticket,1)+1;
    float *old=audition.pcm;
    audition.pcm=NULL;
    audition.cursor=audition.frames=0;
    audition.playing=false;
    pthread_mutex_unlock(&G.audio_mu);
    free(old);
    return ticket;
}

int dj_audition_load(uint64_t ticket,const char *path,float *bins) {
    if (!bins || !path || *path!='/' || ticket!=atomic_load(&audition.ticket)) return 0;
    uint64_t frames=0;
    float *pcm=decode_file_ffmpeg(path,&frames);
    if (!frames || !pcm) { free(pcm);return 0; }
    memset(bins,0,sizeof(float)*AUDITION_BINS);
    for (uint64_t i=0;i<frames;i++) {
        unsigned bin=i*AUDITION_BINS/frames;
        float peak=fmaxf(fabsf(pcm[i*2]),fabsf(pcm[i*2+1]));
        if (peak>bins[bin]) bins[bin]=fminf(1,peak);
    }
    pthread_mutex_lock(&G.audio_mu);
    bool ok=ticket==atomic_load(&audition.ticket) && !audition.pcm;
    if (ok) { audition.pcm=pcm; audition.frames=frames; }
    pthread_mutex_unlock(&G.audio_mu);
    if (!ok) free(pcm);
    return ok;
}

int dj_audition_play(float fraction) {
    pthread_mutex_lock(&G.audio_mu);
    audition.playing=audition.pcm && dj_cue_mode()!=0 && fraction>=0 && fraction<1;
    if (audition.playing) audition.cursor=(uint64_t)(fraction*(double)audition.frames);
    int result=audition.playing;
    pthread_mutex_unlock(&G.audio_mu);
    return result;
}

float dj_audition_position(void) {
    pthread_mutex_lock(&G.audio_mu);
    float ratio=audition.playing?(float)((double)audition.cursor/audition.frames):-1.f;
    pthread_mutex_unlock(&G.audio_mu);
    return ratio;
}

static inline void audition_render(float *left,float *right) {
    if (!audition.playing) return;
    if (!booth.mode) { audition.playing=false; return; }
    const float *p=audition.pcm+2*audition.cursor;
    *left+=p[0]*.65f;
    *right+=p[1]*.65f;
    if (++audition.cursor>=audition.frames) audition.playing=false;
}
