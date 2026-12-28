// Include after stem_mixer.h. Runtime memory stays fixed while the controls
// and track state are protected by the engine's existing audio mutex.
#include "fx_api.h"

enum { FX_RING=DJ_SAMPLE_RATE*3+8, FX_SPACE=2304 };
typedef struct { float l,r; } FXPair;
typedef struct {
    FXPair line[FX_RING], room[6][FX_SPACE];
    int position, filled;
    uint64_t age;
    float wet, phase, feedback, delay;
    FXPair damp, lowpass[4];
    int type, scope;
    const AudioTrackBuf *owner;
} FXRuntime;
static FXRuntime rack[DJ_DECKS];
static const float beat_fractions[]={.0625f,.125f,.25f,.5f,1,2};
static const FXSettings default_fx={.division=3,.mix=35,.feedback=45};

static inline int shifted_key(int number, int semitones) {
    // One semitone advances seven positions on the Camelot wheel.
    return number>0 ? 1+(number-1+7*semitones+96)%12 : 0;
}

static inline void sync_deck_atomics(Deck *d);
static inline bool booth_controlled(int di);

void dj_fx_snapshot(int di, FXSnapshot *s) {
    if (!s) return;
    *s=(FXSnapshot){0};
    if ((unsigned)di>=DJ_DECKS) return;
    Deck *d=&G.decks[di];
    pthread_mutex_lock(&G.audio_mu);
    s->settings=d->fx.configured ? d->fx.settings : default_fx;
    if (d->active) {
        AudioTrackBuf *tb=stem_owner(d->active);
        s->loaded=1;
        s->key=shifted_key(d->active->camelot_num,booth_controlled(di)?0:s->settings.semitones);
        s->major=d->active->camelot_maj;
        s->bpm=d->active->bpm*(1+d->pitch);
        s->status=tb->stem_status;
        s->cached=tb->stem_cached;
        s->stem_quality=tb->stem_quality;
        memcpy(s->title,d->active->title,sizeof s->title-1 < sizeof d->active->title ?
               sizeof s->title-1 : sizeof d->active->title);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

int dj_fx_get(int di, int parameter) {
    FXSnapshot snapshot={0};
    dj_fx_snapshot(di,&snapshot);
    FXSettings f=snapshot.settings;
    switch(parameter) {
        case FX_TYPE: return f.type;
        case FX_SCOPE: return f.scope;
        case FX_DIVISION: return f.division;
        case FX_MIX: return f.mix;
        case FX_FEEDBACK: return f.feedback;
        case FX_SEMITONES: return f.semitones;
        case FX_BYPASS: return f.bypass;
        default: return 0;
    }
}

int dj_fx_set(int di, int parameter, int value) {
    if ((unsigned)di>=DJ_DECKS) return 0;
    Deck *d=&G.decks[di];
    int ok=0;
    pthread_mutex_lock(&G.audio_mu);
    if (!d->active) goto done;
    FXSettings f=d->fx.configured ? d->fx.settings : default_fx;
    switch (parameter) {
        case FX_TYPE:
            if ((unsigned)value>FX_FLANGER) goto done;
            f.type=value;
            f.bypass=0;
            break;
        case FX_SCOPE:
            if ((unsigned)value>4 || (value && !stem_owner(d->active)->parts[0])) goto done;
            f.scope=value;
            break;
        case FX_DIVISION:
            if ((unsigned)value>=sizeof beat_fractions/sizeof *beat_fractions) goto done;
            f.division=value;
            break;
        case FX_MIX:
            if ((unsigned)value>100) goto done;
            f.mix=value;
            break;
        case FX_FEEDBACK:
            if ((unsigned)value>90) goto done;
            f.feedback=value;
            break;
        case FX_SYNC:
        case FX_CLOSEST: {
            if ((unsigned)value>=DJ_DECKS || value==di || booth_controlled(di) || booth_controlled(value)) goto done;
            Deck *other=&G.decks[value];
            if (!other->active || !other->active->camelot_num || !d->active->camelot_num) goto done;
            int target=shifted_key(other->active->camelot_num,other->fx.settings.semitones);
            // Preserve major/minor. A mode mismatch lands on its relative key.
            int distance=(7*(target-d->active->camelot_num)+96)%12;
            value=distance>6 ? distance-12 : distance;
            // Also consider compatible fifths for the same mode. Prefer
            // the exact key on ties, and never transpose across modes.
            if (parameter==FX_CLOSEST && d->active->camelot_maj==other->active->camelot_maj) {
                for (int sign=-1;sign<=1;sign+=2) {
                    int alt=(distance+12+sign*7)%12;
                    if (alt>6) alt-=12;
                    if (abs(alt)<abs(value)) value=alt;
                }
            }
            // A nonzero key change always uses tempo-independent grain reads.
            d->key_lock=true;
            f.semitones=value;
            break;
        }
        case FX_SEMITONES:
            if (value < -12 || value > 12 || (value && booth_controlled(di))) goto done;
            f.semitones=value;
            if (value) d->key_lock=true;
            break;
        case FX_BYPASS: f.bypass=!!value; break;
        default: goto done;
    }
    d->fx.configured=true;
    d->fx.settings=f;
    d->fx.key_step=exp2(f.semitones/12.);
    sync_deck_atomics(d);
    ok=1;
done:
    pthread_mutex_unlock(&G.audio_mu);
    return ok;
}

static inline FXPair fx_stem_sample(const Deck *d, const AudioTrackBuf *tb, double pos, int scope) {
    FXPair send={0};
    if (!scope || !tb->parts[0]) return send;
    int index=scope-1;
    float gain=1-d->fx.stem_mute[index];
    if (gain<=0) return send;
    if (index==1) {
        sample_hermite_stereo(tb->pcm,tb->frames,pos,&send.l,&send.r);
        for(int i=0;i<3;i++){
            float l,r;
            sample_hermite_stereo(tb->parts[i],tb->frames,pos,&l,&r);
            send.l-=l; send.r-=r;
        }
    } else {
        sample_hermite_stereo(tb->parts[index ? index-1 : 0],tb->frames,pos,&send.l,&send.r);
    }
    return (FXPair){send.l*gain,send.r*gain};
}

static inline FXPair fx_combine(FXPair a, FXPair b, float wa, float wb) {
    return (FXPair){a.l*wa+b.l*wb,a.r*wa+b.r*wb};
}

static inline FXPair fx_tap(const FXRuntime *r, int delay) {
    if (delay>r->filled) return (FXPair){0};
    int i=r->position-delay;
    return r->line[i<0 ? i+FX_RING : i];
}

// Invalidate by occupancy, not by clearing multi-megabyte rings in CoreAudio.
static inline void fx_clear(FXRuntime *r) {
    r->position=r->filled=r->age=0;
    r->phase=r->delay=r->wet=0;
    r->damp=(FXPair){0};
    for(int j=0;j<4;j++) r->lowpass[j]=(FXPair){0};
    r->feedback=0;
    r->type=r->scope=0;
    r->owner=NULL;
}

static inline int fx_route(FXRuntime *r, Deck *d) {
    FXSettings *f=&d->fx.settings;
    if (r->owner && r->owner!=d->active) fx_clear(r);
    bool changing=f->type!=r->type || f->scope!=r->scope;
    if (changing && r->wet<=0) {
        fx_clear(r);
        r->owner=d->active;
        r->type=f->type;
        r->scope=f->scope;
        changing=false;
    }
    if (!r->type) return 0;
    float target=changing || f->bypass ? 0.f : f->mix*.01f;
    r->wet+=fmaxf(-1.f/240,fminf(1.f/240,target-r->wet));
    r->feedback+=.005f*(f->feedback*.01f-r->feedback);
    if (r->wet<=0 && (r->age || r->filled)) fx_clear(r);
    return r->wet>0 ? r->scope : 0;
}

// Keep feedback bounded independently of the master limiter. Below the
// knee, the insert is exactly linear so dry material keeps its dynamics.
static inline float fx_safe(float x) {
    if (!isfinite(x)) return 0;
    if (fabsf(x)<=.85f) return x;
    float over=fabsf(x)-.85f;
    return copysignf(.85f+.15f*over/(.15f+over),x);
}

static inline void fx_process(FXRuntime *r, const Deck *d, FXPair send, float *l, float *rr) {
    if (r->wet<=0 || !r->type) return;
    if (!r->scope) send=(FXPair){*l,*rr};
    float bpm=d->active->bpm>0 ? d->active->bpm*(1+d->pitch) : 120;
    float period=60.f*DJ_SAMPLE_RATE*beat_fractions[d->fx.settings.division]/fmaxf(40,bpm);
    FXPair out={0};
    float feedback=r->feedback;
    if (r->type==FX_REVERB) {
        // Four damped combs and two all-pass diffusers, with stereo offsets.
        static const int lengths[]={1223,1493,1733,2011,557,347};
        for (int i=0;i<6;i++) {
            int n=lengths[i]+(int)(i*3);
            int a=r->age%n, b=r->age%(n+23);
            FXPair old={r->age<n ? 0 : r->room[i][a].l, r->age<n+23 ? 0 : r->room[i][b].r};
            if (i<4) {
                float decay=.40f+feedback*.6f;
                r->lowpass[i]=fx_combine(old,r->lowpass[i],.68f,.32f);
                FXPair v=fx_combine(send,r->lowpass[i],.25f,decay);
                r->room[i][a].l=v.l; r->room[i][b].r=v.r;
                out=fx_combine(out,old,1,1);
            } else {
                FXPair v=fx_combine(out,old,1,.52f);
                r->room[i][a].l=v.l; r->room[i][b].r=v.r;
                out=fx_combine(old,v,1,-.52f);
            }
        }
        r->age++;
    } else {
        float delay=period;
        if (r->type==FX_FLANGER) {
            r->phase+=1.f/(period*4);
            if (r->phase>=1) r->phase-=1;
            delay=155+134*sinf(2*PI_F*r->phase);
        }
        if (r->delay<=0) r->delay=delay;
        r->delay+=.002f*(delay-r->delay);
        int tap=(int)r->delay;
        float frac=r->delay-tap;
        out=fx_combine(fx_tap(r,tap),fx_tap(r,tap+1),1-frac,frac);
        if (r->type==FX_ECHO) {
            r->damp=fx_combine(out,r->damp,.27f,.73f);
            out=r->damp;
        }
        FXPair repeat=r->type==FX_DELAY ? (FXPair){out.r,out.l} : out;
        FXPair write=fx_combine(send,repeat,1,feedback);
        r->line[r->position]=(FXPair){fx_safe(write.l),fx_safe(write.r)};
        if (++r->position==FX_RING) r->position=0;
        if (r->filled<FX_RING) r->filled++;
        if (r->type==FX_FLANGER) out=fx_combine(send,out,.5f,.5f);
    }
    // Replacing just the selected stem leaves every other stem at unity.
    *l+=r->wet*(fx_safe(out.l)-send.l);
    *rr+=r->wet*(fx_safe(out.r)-send.r);
}
