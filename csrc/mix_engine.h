// Included after booth.h in dj_engine.c. All state except the fader mirror
// belongs to audio_mu. No allocation, scheduling or file access during render.
#include "mix_api.h"
typedef struct {
    int from;
    bool active,blend,start_target;
    uint64_t generation[2],elapsed,length,delay;
    float start_xf,prev_pitch[2],start_bpm,end_bpm;
} MixFade;
static MixFade mix_fade;
static uint64_t mix_takeover;
static int mix_effect;
static _Atomic uint32_t mix_position;

float dj_mix_position(void) { return atomic_load_f32(&mix_position); }

static void mix_abort(void) {
    ++mix_takeover;
    // The user takes over at the exact audible tempo and fader position.
    mix_fade.active=false;
}

void dj_mix_stop(void) {
    pthread_mutex_lock(&G.audio_mu);
    mix_abort();
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_mix_effect(int effect) {
    if ((unsigned)effect>MIX_DISSOLVE) return;
    pthread_mutex_lock(&G.audio_mu);
    mix_effect=effect;
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_mix_levels(int base,int row,int column,float value) {
    if ((base!=0 && base!=2) || (unsigned)row>=4 || (unsigned)column>=3 || !isfinite(value)) return;
    pthread_mutex_lock(&G.audio_mu);
    if (column==1) mix_balance[base/2][row]=fminf(1,fmaxf(-1,value));
    else G.decks[base+column/2].fx.stem_trim[row]=1-fminf(1,fmaxf(0,value));
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_mix_status(MixStatus *state) {
    *state=(MixStatus){0};
    pthread_mutex_lock(&G.audio_mu);
    for (int i=0;i<DJ_DECKS;i++) {
        Deck *d=G.decks+i;
        MixDeck *t=state->deck+i;
        t->loaded=!!d->active;
        t->loading=d->loading;
        t->playing=d->playing;
        t->controlled=booth_controlled(i)||d->scrub_active;
        for(int j=0;j<4;j++) t->level[j]=1-d->fx.stem_trim[j];
        if (!d->active) continue;
        t->ended=d->pos>=d->active->frames-4;
        t->stems=stem_owner(d->active)->stem_status;
        t->generation=d->active->generation;
        t->remaining=(d->active->frames-d->pos)/DJ_SAMPLE_RATE/fmax(.25,1+d->pitch);
        memcpy(t->path,d->active->path,sizeof t->path);
        memcpy(t->title,d->active->title,sizeof t->title);
    }
    memcpy(state->balance,mix_balance,sizeof mix_balance);
    state->takeover=mix_takeover;
    state->effect=mix_effect;
    state->fading=mix_fade.active;
    state->side=mix_fade.from;
    state->blending=mix_fade.blend;
    if(mix_fade.active) state->progress=(float)mix_fade.elapsed/mix_fade.length;
    pthread_mutex_unlock(&G.audio_mu);
}

static bool mix_busy(int base) {
    for (int i=0;i<DJ_DECKS;i++) {
        Deck *d=G.decks+i;
        if ((i&2)!=base) {
            if (d->playing || d->scrub_active) return true;
        } else if (booth_controlled(i) || d->scrub_active || d->loading ||
                   d->fx.reverse || d->fx.censor || d->fx.rolling) return true;
    }
    return false;
}

static void mix_play_deck(Deck *d) {
    d->playing=true;
    d->scrub_vel=1+d->pitch;
    d->kl_inited=false;
    d->synced=false;
}

// Start the first loaded queue entry, or recover when the previous track
// finished before the replacement was ready. Never restart a different load.
int dj_mix_play(int di,uint64_t generation) {
    if ((unsigned)di>=DJ_DECKS) return 0;
    int result=0;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d=G.decks+di;
    if (!mix_busy(di&2) && !mix_fade.active && d->active &&
        d->active->generation==generation && !d->playing && !G.decks[di^1].playing) {
        if (d->pos>=d->active->frames-4) d->pos=d->cue_main;
        G.crossfader=di&1 ? 1 : -1;
        atomic_store_f32(&mix_position,G.crossfader);
        mix_play_deck(d);
        sync_deck_atomics(d);
        result=1;
    }
    pthread_mutex_unlock(&G.audio_mu);
    return result;
}

// Return 2 when armed but too early, 1 when scheduled, 0 when unsafe.
int dj_mix_begin(int from,int bars,int blend,int automatic) {
    if ((unsigned)from>=DJ_DECKS || bars<1 || bars>32) return 0;
    int result=0;
    pthread_mutex_lock(&G.audio_mu);
    Deck *a=G.decks+from,*b=G.decks+(from^1);
    if (mix_fade.active || mix_busy(from&2) || !a->active || !b->active || !a->playing ||
        (automatic && b->playing)) goto done;
    if (a->loop_active || b->loop_active || a->fx.chain.count || b->fx.chain.count) {result=automatic?2:0;goto done;}
    if (!b->playing && b->pos>=b->active->frames-4) b->pos=b->cue_main;
    double start=a->active->bpm*(1+a->pitch),end=b->active->bpm*(1+b->pitch);
    // A wide mismatch or unreliable grid falls back to a plain timed dissolve.
    bool matched=blend && start>40 && end>40 && start/b->active->bpm>=.5 &&
        start/b->active->bpm<=1.5 && end/a->active->bpm>=.5 && end/a->active->bpm<=1.5;
    double duration=bars*4*60.*DJ_SAMPLE_RATE/(matched?(start+end)*.5:(start>40?start:120));
    double rate_a=matched?(start+end)*.5/a->active->bpm:1+a->pitch;
    double rate_b=matched?(start+end)*.5/b->active->bpm:1+b->pitch;
    duration=fmin(duration,.48*(b->active->frames-b->pos)/rate_b);
    double left=a->active->frames-a->pos;
    if (automatic) {
        uint64_t end_frame=a->active->mix_end ? a->active->mix_end : a->active->frames;
        left=end_frame-a->pos;
        // Prefer an analyzed outro when it fits the selected transition length.
        double trigger=end_frame-duration*rate_a;
#ifdef SANGUINE_SECTIONS
        double section=section_prev_boundary(a->active,end_frame-1);
        if (section>0 && section<trigger && trigger-section<duration*rate_a*.20)
            trigger=section;
#endif
        if (a->pos<trigger) {result=2;goto done;}
    }
    uint64_t delay=0;
    if (matched && !b->playing) {
        double beat=60.*DJ_SAMPLE_RATE/a->active->bpm;
        double phase=(a->pos-a->active->first_beat_sec*DJ_SAMPLE_RATE)/beat;
        double incoming=(b->pos-b->active->first_beat_sec*DJ_SAMPLE_RATE)*b->active->bpm/(60.*DJ_SAMPLE_RATE);
        double wait=incoming-phase;
        delay=llround((wait-floor(wait))*beat/(1+a->pitch));
        if (delay*(1+a->pitch)>left*.35) delay=0;
    }
    // A stopped destination must not enter at half volume when the mixer
    // was centered. Let the existing smoothed fader settle before playback.
    float source_side=(from&1)?1:-1;
    if (!b->playing && fabsf(G.xf_cur-source_side)>.005f) {
        uint64_t settle=DJ_SAMPLE_RATE/32;
        if (delay<settle && matched) {
            uint64_t next=delay+(uint64_t)(60.*DJ_SAMPLE_RATE/start);
            if (next*(1+a->pitch)<left*.35) delay=next;
        }
        if (delay<settle && settle*(1+a->pitch)<left*.35) delay=settle;
    }
    if (!b->playing) G.crossfader=source_side;
    duration=fmin(duration,(left-delay*(1+a->pitch))/rate_a);
    if (duration<1) duration=1;
    mix_fade=(MixFade){.from=from,.active=true,.blend=matched,.start_bpm=start,.end_bpm=end,
        .start_target=!b->playing,.prev_pitch={a->pitch,b->pitch},.start_xf=G.crossfader,
        .length=(uint64_t)duration,.delay=delay,
        .generation={a->active->generation,b->active->generation}};
    a->synced=b->synced=false;
    result=1;
done:
    pthread_mutex_unlock(&G.audio_mu);
    return result;
}

static inline void mix_tick(void) {
    MixFade *m=&mix_fade;
    if(!m->active) return;
    Deck *a=G.decks+m->from,*b=G.decks+(m->from^1);
    if (!a->active || !b->active || a->loop_active || b->loop_active ||
        a->fx.chain.count || b->fx.chain.count || mix_busy(m->from&2) ||
        a->active->generation!=m->generation[0] ||
        b->active->generation!=m->generation[1] || a->loading || b->loading ||
        (b->playing!=(!m->start_target || m->elapsed>0)) || (!a->playing && a->pos<a->active->frames-4)) {
        mix_abort(); return;
    }
    if (m->delay && a->playing) { --m->delay;return; }
    if (!m->elapsed && !b->playing) mix_play_deck(b);
    float t=(float)++m->elapsed/m->length;
    if (m->blend) {
        double bpm=m->start_bpm+(m->end_bpm-m->start_bpm)*t;
        a->pitch=bpm/a->active->bpm-1;
        b->pitch=bpm/b->active->bpm-1;
        if (m->elapsed==1) b->scrub_vel=1+b->pitch;
    }
    float target=(m->from&1)?-1:1;
    G.crossfader=m->start_xf+(target-m->start_xf)*t;
    if(m->elapsed>=m->length || !a->playing) {
        m->active=false;
        G.crossfader=target;
        a->playing=false;
        if (m->blend) { a->pitch=m->prev_pitch[0]; b->pitch=m->prev_pitch[1]; }
    }
}

// These effects follow the fader, independent of the per-deck FX unit.
// Pre-fader headphone cue stays dry. Replacing the track invalidates the
// delay history in O(1), so prior audio cannot leak into a different song.
enum { MIX_LINE=DJ_SAMPLE_RATE };
typedef struct {
    uint64_t generation;
    int head,filled,effect;
    float wet,low_l,low_r,delay;
    FXPair line[MIX_LINE];
} MixFilter;
static MixFilter mix_filters[DJ_DECKS];

static inline void mix_process(int di,Deck *d,float *l,float *r) {
    MixFilter *f=mix_filters+di;
    if (f->generation!=d->active->generation) {
        f->generation=d->active->generation;
        f->head=f->filled=0;
        f->wet=f->low_l=f->low_r=f->delay=0;
        f->effect=mix_effect;
    }
    if (!mix_effect && !f->wet) { f->effect=MIX_FADE; return; }
    if (mix_effect!=f->effect && !f->wet) {
        f->effect=mix_effect;
        f->head=f->filled=0;
        f->delay=f->low_l=f->low_r=0;
    }
    float weight=1-G.xf_cur*G.xf_cur;
    float target=(mix_effect==f->effect && mix_effect) ? weight : 0;
    f->wet+=fmaxf(-1.f/240,fminf(1.f/240,target-f->wet));
    float l0=*l,r0=*r;
    if (f->effect==MIX_SWEEP || f->effect==MIX_DISSOLVE) {
        float coeff=.008f+.18f*f->wet*f->wet;
        f->low_l+=coeff*(l0-f->low_l);
        f->low_r+=coeff*(r0-f->low_r);
        *l-=.94f*f->wet*f->low_l;
        *r-=.94f*f->wet*f->low_r;
    }
    if (f->effect==MIX_ECHO || f->effect==MIX_DISSOLVE) {
        double bpm=d->active->bpm*(1+d->pitch);
        float beats=fmin(MIX_LINE-2,DJ_SAMPLE_RATE*30./(bpm>40?bpm:120));
        f->delay=f->delay ? f->delay+.002f*(beats-f->delay) : beats;
        int delay=(int)f->delay;
        FXPair tap={0};
        if (f->filled>=delay) {
            int k=(f->head+MIX_LINE-delay)%MIX_LINE;
            tap=f->line[k];
            float frac=f->delay-delay;
            if (f->filled>delay) tap=fx_combine(tap,f->line[k?k-1:MIX_LINE-1],1-frac,frac);
        }
        f->line[f->head]=(FXPair){l0+.34f*tap.r,r0+.34f*tap.l};
        f->head=(f->head+1)%MIX_LINE;
        if (f->filled<MIX_LINE) ++f->filled;
        *l+=.45f*f->wet*tap.l;
        *r+=.45f*f->wet*tap.r;
    }
}
