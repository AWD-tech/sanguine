// Included by dj_engine.c. All clock and sample cursors are audio-thread
// owned. Data crosses the thread boundary only at block boundaries.
#pragma once
#include "live_api.h"

enum { LiveHitLength=DJ_SAMPLE_RATE/2 };
struct LiveClip {
    uint32_t frames;
    float *samples;
};
typedef struct {
    _Atomic uint32_t setting;
    _Atomic(LiveClip *) pending, retired[2];
    LiveClip *clip;
    int mask, beats, cursor;
    float gain, target;
    float hit[LiveHitLength];
} LiveLayer;
static struct {
    _Atomic bool ready;
    _Atomic int transport, source, step, running, section;
    _Atomic uint32_t bpm, bar, crossfader;
    LiveLayer lanes[LiveLayers];
    bool requested, playing, clock;
    int lastStep;
    double beat, increment;
    float fade;
} live;
static LiveClip liveBuiltin;

int dj_live_default(int i) {
    static const uint16_t patterns[LiveLayers]={
        0x1111,0x1010,0x4444,0x0400,0x9292,0x2080,0x4104,0x8000
    };
    return (unsigned)i<LiveLayers ? patterns[i] : 0;
}

static void live_dispose(LiveClip *c) {
    if (c && c!=&liveBuiltin) {free(c->samples);free(c);}
}

// Decode only local clips. The one-frame overflow sentinel distinguishes
// an exact 30 s clip from a silently truncated song.
LiveClip *dj_live_decode(const char *path) {
    if (!path || path[0]!='/') return NULL;
    uint64_t n=0;
    float *pcm=decode_coreaudio_limit(path,&n,DJ_SAMPLE_RATE*30+1);
    if (!pcm || n<128 || n>DJ_SAMPLE_RATE*30) {free(pcm);return NULL;}
    for (uint64_t i=0;i<n;i++) {
        // Suppress clicks at the wrap point of a loosely trimmed loop.
        float gain=fminf(1,fminf(i,n-1-i)/64.f);
        for (int k=0;k<2;k++) {
            float v=pcm[2*i+k];
            pcm[2*i+k]=isfinite(v)?gain*fmaxf(-1,fminf(1,v)):0;
        }
    }
    LiveClip *clip=malloc(sizeof *clip);
    if (!clip) {free(pcm);return NULL;}
    clip->samples=pcm; clip->frames=(uint32_t)n;
    return clip;
}

void dj_live_replace(int lane,LiveClip *clip) {
    if ((unsigned)lane>=LiveLayers || !atomic_load(&live.ready)) {live_dispose(clip);return;}
    LiveLayer *l=&live.lanes[lane];
    // Replaced buffers are only freed by the control side. If two imports
    // arrive in one block, the latest wins without leaking the superseded one.
    live_dispose(atomic_exchange(&l->pending,clip ? clip : &liveBuiltin));
    // One swap may still be retiring the previous clip while we publish.
    for (int k=0;k<2;k++) live_dispose(atomic_exchange(&l->retired[k],NULL));
}

void dj_live_layer(int lane,int active,int level,int mask,int beats) {
    if ((unsigned)lane>=LiveLayers || (unsigned)level>100 || beats<1 || beats>32 || (beats&(beats-1))) return;
    uint32_t setting=(mask&65535u)|((uint32_t)level<<16)|((uint32_t)beats<<24)|(active?1u<<31:0);
    atomic_store(&live.lanes[lane].setting,setting);
}

void dj_live_transport(int run,int source,int bpm) {
    if (source< -1 || source>DJ_DECKS || bpm<40 || bpm>240) return;
    atomic_store(&live.transport,(bpm<<8)|((source+1)<<1)|!!run);
}

void dj_live_init(void) {
    if (atomic_load(&live.ready)) return;
    // Render eight original percussion one-shots once, outside Core Audio.
    uint32_t seed=7431;
    float prev=0;
    for (int i=0;i<LiveHitLength;i++) {
        float t=(float)i/DJ_SAMPLE_RATE;
        seed=1664525u*seed+1013904223u;
        float noise=(float)(seed>>8)/8388608.f-1;
        float hi=.5f*(noise-prev);prev=noise;
        float attack=fminf(1,i/18.f)*fminf(1,(LiveHitLength-1-i)/96.f);
        float hits[LiveLayers]={
            sinf(2*PI_F*(47*t+2.9f*(1-expf(-38*t))))*expf(-12*t),
            (.60f*noise+.4f*sinf(2*PI_F*185*t))*expf(-21*t),
            .57f*hi*expf(-98*t),
            .48f*hi*expf(-14*t),
            .41f*hi*expf(-39*t)*(1+.4f*sinf(2*PI_F*90*t)),
            noise*(.62f+.32f*cosf(2*PI_F*91*t))*expf(-24*t),
            .58f*sinf(2*PI_F*680*t)*expf(-85*t),
            .7f*sinf(2*PI_F*(99*t+.8f*(1-expf(-60*t))))*expf(-20*t)
        };
        for (int j=0;j<LiveLayers;j++) live.lanes[j].hit[i]=hits[j]*attack*.5f;
    }
    for (int i=0;i<LiveLayers;i++) {
        live.lanes[i].cursor=LiveHitLength;
        dj_live_layer(i,i<3,65,dj_live_default(i),4);
    }
    dj_live_transport(0,-1,120);
    atomic_store(&live.step,-1);
    live.lastStep=-1;
    atomic_store(&live.ready,true);
}

static void live_shutdown(void) {
    // AudioOutputUnitStop has returned; there is no outstanding reader.
    atomic_store(&live.ready,false);
    for (int i=0;i<LiveLayers;i++) {
        LiveLayer *l=&live.lanes[i];
        live_dispose(l->clip); l->clip=NULL;
        live_dispose(atomic_exchange(&l->pending,NULL));
        for (int k=0;k<2;k++) live_dispose(atomic_exchange(&l->retired[k],NULL));
    }
    live.requested=live.playing=live.clock=false;
    live.beat=live.fade=0;
    atomic_store(&live.running,0);
}

void dj_live_snapshot(LiveSnapshot *state) {
    *state=(LiveSnapshot){.source=atomic_load(&live.source),.running=atomic_load(&live.running),
        .step=atomic_load(&live.step),.section=atomic_load(&live.section),
        .bpm=atomic_load_f32(&live.bpm),.bar=atomic_load_f32(&live.bar),
        .crossfader=atomic_load_f32(&live.crossfader),
        .level=fmaxf(atomic_load_f32(&G.a_master_vu_l),atomic_load_f32(&G.a_master_vu_r))};
}

// Auto follows the most audible playing deck. An explicit deck waits for
// playback rather than unexpectedly switching to the internal clock.
static inline bool live_begin_block(void) {
    if (!atomic_load(&live.ready)) return false;
    int control=atomic_load(&live.transport);
    int source=((control>>1)&7)-1;
    bool run=control&1;
    int clock=-1;
    float best=-1;
    for (int i=0;i<DJ_DECKS;i++) {
        Deck *d=&G.decks[i];
        if (source==0 || (source>0 && source!=i+1) || !d->playing || !d->active ||
            !(d->active->bpm>=40 && d->active->bpm<=400)) continue;
        float weight=d->gain_cur*(1+(i&1 ? G.xf_cur:-G.xf_cur));
        if (weight>best) {best=weight;clock=i;}
    }
    float bpm=control>>8;
    int section=0;
    if (clock>=0) {
        Deck *d=&G.decks[clock];
        // Find the section on the same transport snapshot as the OSC beat.
        // Index 0 denotes unavailable. No UI lock or title lookup is needed.
        int end=d->active->sections.count;
        while (section<end) {
            int mid=(section+end)/2;
            if (section_frame(d->active,mid)<=d->pos) section=mid+1;
            else end=mid;
        }
        double rate=d->scrub_vel>.01?d->scrub_vel:1.+d->pitch;
        bpm=(float)(d->active->bpm*fmin(2,fmax(.25,rate)));
        live.beat=(d->pos/DJ_SAMPLE_RATE-d->active->first_beat_sec)*d->active->bpm/60.;
    } else if (!live.requested) live.beat=0;
    live.increment=bpm/(60.*DJ_SAMPLE_RATE);
    live.clock=clock>=0 || (source<=0 && run);
    live.requested=run;
    if (!run || !live.clock) {live.playing=false;live.lastStep=-1;}
    for (int i=0;i<LiveLayers;i++) {
        LiveLayer *l=&live.lanes[i];
        if (atomic_load(&l->pending)) {
            int slot=atomic_load(&l->retired[0])?1:0;
            if (atomic_load(&l->retired[slot])) continue;
            LiveClip *next=atomic_exchange(&l->pending,NULL);
            if (next) {
                LiveClip *old=l->clip;
                l->clip=next==&liveBuiltin ? NULL : next;
                l->gain=0;l->cursor=LiveHitLength;
                atomic_store(&l->retired[slot],old);
            }
        }
        uint32_t setting=atomic_load(&l->setting);
        l->target=(setting>>31)?((setting>>16)&127)*.01f:0;
        l->mask=setting&65535;
        l->beats=(setting>>24)&63;
    }
    double bar=live.beat*.25;
    atomic_store_f32(&live.bar,(float)(bar-floor(bar)));
    atomic_store_f32(&live.bpm,live.clock ? bpm:0);
    atomic_store(&live.source,clock+1);
    atomic_store(&live.section,section);
    atomic_store(&live.step,live.clock ? ((int)floor(live.beat*4)&15):-1);
    atomic_store(&live.running,live.playing);
    atomic_store_f32(&live.crossfader,G.xf_cur);
    return (run && live.clock) || live.fade>0;
}

static inline void live_render(float *left,float *right) {
    double beat=live.beat;
    live.beat+=live.increment;
    int step=(int)floor(beat*4)&15;
    bool tick=step!=live.lastStep && live.lastStep>=0;
    live.lastStep=step;
    if (live.requested && live.clock && !live.playing && (beat-floor(beat)<live.increment*1.01 || (tick && !(step&3)))) {
        for (int i=0;i<LiveLayers;i++) live.lanes[i].cursor=LiveHitLength;
        live.playing=true;
        tick=true;
    }
    if (!live.playing && live.fade<=0) return;
    live.fade=live.playing ? fminf(1,live.fade+1.f/96) : fmaxf(0,live.fade-1.f/128);
    float a=0,b=0;
    for (int i=0;i<LiveLayers;i++) {
        LiveLayer *l=&live.lanes[i];
        l->gain+=fmaxf(-1.f/192,fminf(1.f/192,l->target-l->gain));
        if (l->clip) {
            if (l->gain<=0) continue;
            double cycles=beat/l->beats;
            double pos=(cycles-floor(cycles))*l->clip->frames;
            uint32_t j=(uint32_t)pos;
            if (j>=l->clip->frames) j=0;
            uint32_t k=j+1==l->clip->frames?0:j+1;
            float frac=(float)(pos-floor(pos));
            float *pcm=l->clip->samples;
            a+=(pcm[2*j]+frac*(pcm[2*k]-pcm[2*j]))*l->gain;
            b+=(pcm[2*j+1]+frac*(pcm[2*k+1]-pcm[2*j+1]))*l->gain;
        } else {
            if (tick && (l->mask&(1<<step))) l->cursor=0;
            if (l->cursor<LiveHitLength) {
                float hit=l->gain*l->hit[l->cursor++];
                a+=hit;b+=hit;
            }
        }
    }
    *left+=a*live.fade;*right+=b*live.fade;
}
