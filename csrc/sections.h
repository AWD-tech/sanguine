// Compiled once in dj_engine.c. Build maps on the decode worker. A deck owns
// its playback queue separately so duplicates may follow different chains.
#define SANGUINE_SECTIONS 1

typedef struct { double level, bass, treble; } SGBar;

static SGBar section_bars(const AudioTrackBuf *t,double start,double end) {
    int lo=(int)fmax(0,floor(start*DJ_WAVE_BINS/t->frames));
    int hi=(int)fmin(DJ_WAVE_BINS,ceil(end*DJ_WAVE_BINS/t->frames));
    SGBar sum={0};
    for (int i=lo;i<hi;i++) {
        sum.level+=t->wave_rms[i]+.25*t->wave_peak[i];
        sum.bass+=t->wave_low[i];
        sum.treble+=t->wave_high[i];
    }
    double scale=1./fmax(1,hi-lo);
    return (SGBar){sum.level*scale,sum.bass*scale,sum.treble*scale};
}

static double section_difference(SGBar a,SGBar b) {
    return .48*fabs(a.level-b.level)/(a.level+b.level+5)
          +.32*fabs(a.bass-b.bass)/(a.bass+b.bass+6)
          +.20*fabs(a.treble-b.treble)/(a.treble+b.treble+6);
}

static void section_analyze(AudioTrackBuf *t,double bpm) {
    SGSectionMap *map=&t->sections;
    map->count=0;
    if (t->frames < DJ_SAMPLE_RATE*4) return;
    int first=-1;
    for (int j=0;j<SGEnvelope;j++) {
        uint8_t peak=0;
        for (int i=j*DJ_WAVE_BINS/SGEnvelope;i<(j+1)*DJ_WAVE_BINS/SGEnvelope;i++)
            if (t->wave_peak[i]>peak) peak=t->wave_peak[i];
        map->peak[j]=peak;
        if (first<0 && peak>12) first=j;
    }
    if (first<0) return;
    // Anchor to the earliest audible bar on the detected grid. With no
    // trustworthy tempo we can still mark energy changes, but never sync.
    double bar=DJ_SAMPLE_RATE*240./(bpm>=41 && bpm<=400?bpm:120);
    double start=first*(double)t->frames/SGEnvelope;
    double anchor=t->first_beat_sec*DJ_SAMPLE_RATE;
    if (bpm>40) start=fmax(0,anchor+round((start-anchor)/bar)*bar);
    if (start>=t->frames-4) return;
    map->frame[0]=start;
    map->count=1;
    // On long recordings increase the minimum phrase length to keep the
    // complete track represented. Compare two bars on each side of a cut.
    int bars=(int)ceil((t->frames-start)/bar);
    int minBars=4;
    while (bars>minBars*SGMaxSections) minBars*=2;
    int previous=0;
    while (map->count<SGMaxSections && bars-previous>=minBars+3) {
        int candidate=0;
        double best=.135;
        int last=previous+4*minBars;
        for (int i=previous+minBars;i<=last && i<=bars-3;i++) {
            double frame=start+i*bar;
            SGBar before=section_bars(t,frame-2*bar,frame);
            SGBar after=section_bars(t,frame,frame+2*bar);
            double score=section_difference(before,after);
            if (i%4==0) score*=1.25;
            if (i%8==0) score*=1.2;
            // Stop at the first strong change, not the loudest in a song.
            if (score>best) { best=score; candidate=i; }
            if (candidate && i>=candidate+2) break;
        }
        if (!candidate && last<=bars-3) candidate=last;
        if (!candidate) break;
        map->frame[map->count++]=start+candidate*bar;
        previous=candidate;
    }
    // Labels describe energy and texture. A hook is a recurring high-energy
    // section, not a claim to have recognized any particular lyrics.
    SGBar avg=section_bars(t,start,t->frames),sections[SGMaxSections];
    for (int i=0;i<map->count;i++) {
        double a=map->frame[i], b=i+1<map->count?map->frame[i+1]:t->frames;
        SGBar now=sections[i]=section_bars(t,a,b);
        SGBar head=section_bars(t,a,fmin(b,a+2*bar));
        SGBar tail=section_bars(t,fmax(a,b-2*bar),b);
        int kind=SGGroove;
        if (!i) kind=SGIntro;
        else if (i==map->count-1 && (now.level<avg.level || tail.level<head.level*.8)) kind=SGOutro;
        else if (tail.level>head.level*1.35 && tail.treble>head.treble*1.15) kind=SGBuild;
        else if (now.level<avg.level*.72 || now.bass<avg.bass*.42) kind=SGBreak;
        else if (head.bass>sections[i-1].bass*1.5 && head.level>=avg.level) kind=SGDrop;
        if (kind==SGGroove && now.level>avg.level*1.04) {
            for (int j=1;j<i-1;j++) if (section_difference(sections[j],now)<.08) {
                kind=SGHook;
                if (map->kind[j]==SGGroove) map->kind[j]=SGHook;
                break;
            }
        }
        map->kind[i]=kind;
    }
}

// Reproject the detected boundaries to the current bar grid, so editing
// tempo or moving the first beat never leaves cues between downbeats.
static inline double section_frame(const AudioTrackBuf *t,int i) {
    double f=t->sections.frame[i];
    if (t->bpm>40 && t->bpm<=400) {
        double anchor=t->first_beat_sec*DJ_SAMPLE_RATE,bar=DJ_SAMPLE_RATE*240./t->bpm;
        f=anchor+round((f-anchor)/bar)*bar;
    }
    return fmax(0,fmin(f,(double)t->frames-4));
}
static inline double section_next_boundary(const AudioTrackBuf *t,double position) {
    if (!t) return 0;
    for (int i=0;i<t->sections.count;i++) {
        double f=section_frame(t,i);
        if (f>position) return f;
    }
    return t->frames;
}
static inline double section_prev_boundary(const AudioTrackBuf *t,double position) {
    if (!t) return 0;
    for (int i=t->sections.count-1;i>=0;i--) {
        double f=section_frame(t,i);
        if (f<=position) return f;
    }
    return 0;
}

static void section_arm(Deck *d) {
    d->fx.chain.origin=section_prev_boundary(d->active,d->pos);
    d->fx.chain.trigger=fmin(d->active->frames-4,section_next_boundary(d->active,d->pos));
}

// Called under audio_mu after each rendered frame only for an armed deck.
// No allocation, I/O or sampling the UI clock, even on the final section.
static inline void section_tick(Deck *d) {
    SGSectionChain *q=&d->fx.chain;
    if (!d->playing || d->scrub_active || d->fx.censor ||
        d->fx.reverse || d->fx.rolling || d->loop_active || booth_controlled((int)(d-G.decks))) return;
    // A hot cue, jog or external seek can move past the armed section.
    // Re-arm there instead of immediately undoing the user's transport move.
    if (d->pos<q->origin || d->pos>q->trigger+2) { section_arm(d); return; }
    if (d->pos<q->trigger) return;
    if (q->index[0]>=d->active->sections.count) {q->count=0;return;}
    double delta=fmin(2,d->pos-q->trigger);
    double target=section_frame(d->active,q->index[0]);
    --q->count;
    memmove(q->index,q->index+1,(size_t)q->count);
    if (fabs(d->pos-target)>3) begin_deck_xfade(d,target+delta);
    if (q->count) section_arm(d);
}
