// Exercise segmentation with synthetic alternating dynamic ranges. No device.
#include "../csrc/dj_engine.c"
#include <assert.h>
extern void sections_ui(void);

static AudioTrackBuf tracks[2];
static const double bar=DJ_SAMPLE_RATE*2.;
static void make_track(int di) {
    AudioTrackBuf *t=&tracks[di];
    t->frames=32*bar;
    t->generation=71;
    t->bpm=120;
    section_analyze(t,120);
    assert(t->sections.count==0);
    const int levels[4]={60,210,55,190};
    for (int i=0;i<DJ_WAVE_BINS;i++) {
        int l=levels[i*4/DJ_WAVE_BINS];
        t->wave_rms[i]=l*.7;
        t->wave_peak[i]=l+30*sin(.05*i);
        t->wave_low[i]=l;
        t->wave_high[i]=l/2;
    }
    section_analyze(t,120);
    assert(t->sections.count==4);
    assert(t->sections.kind[0]==SGIntro && t->sections.kind[1]==SGDrop && t->sections.kind[2]==SGBreak);
    assert(section_next_boundary(t,0)==8*bar && section_prev_boundary(t,16*bar)==16*bar);
    assert(section_next_boundary(t,24*bar)==t->frames);
    t->first_beat_sec=.125;
    assert(section_frame(t,1)==8*bar+.125*DJ_SAMPLE_RATE);
    t->first_beat_sec=0;
    strcpy(t->title,di?"Studio test · Pulse B":"Studio test · Pulse A");
    Deck *d=&G.decks[di];
    d->active=t;
    for (int i=0;i<8;i++) d->hot_cues[i]=-1;
}
int main(void) {
    pthread_mutex_init(&G.audio_mu,NULL);
    make_track(0); make_track(1);
    assert(section_pad_index(13,7)==12 && section_pad_index(3,3)<0);
    Deck *d=&G.decks[0],*o=&G.decks[1];
    d->hot_cues[0]=4*bar;
    assert(dj_section_action(0,71,SGFill,0)==4 && d->hot_cues[0]==4*bar);
    assert(!dj_section_action(0,71,SGFill,0));
    assert(dj_section_action(0,70,SGJump,1)<0 && d->pos==0);
    assert(dj_section_action(0,71,SGJump,1)==1 && d->pos==8*bar && !d->playing);
    assert(dj_section_action(0,71,SGAppend,3)==1 && dj_section_action(0,71,SGAppend,1)==1);
    d->playing=true;
    d->pos=18*bar;
    section_tick(d);
    assert(d->pos==18*bar && d->fx.chain.trigger==24*bar);
    d->pos=16*bar-1;
    section_tick(d);
    assert(d->fx.chain.count==2);
    d->pos+=1.25;
    section_tick(d);
    assert(d->pos==24*bar+.25 && d->fx.chain.count==1);
    d->pos=d->active->frames-4;
    section_tick(d);
    assert(d->pos==8*bar && !d->fx.chain.count);
    assert(dj_section_action(0,71,SGAlign,0)==SGPlayMismatch);
    o->playing=true;
    o->pos=3*bar;
    o->pitch=.125;
    assert(dj_section_action(0,71,SGAlign,0)==1 && d->synced && d->pitch==o->pitch);
    assert(section_next_boundary(d->active,d->pos)-d->pos==5*bar);
    SGSectionSnapshot snapshot;
    assert(dj_section_snapshot(0,&snapshot) && snapshot.current==1);
    for (int i=0;i<8;i++) assert(dj_section_action(0,71,SGAppend,i%4)==1);
    assert(dj_section_action(0,71,SGAppend,0)==SGQueueFull);
    assert(dj_section_action(0,71,SGClear,0)==1 && !d->fx.chain.count);
    sections_ui();
    puts("Sections, cue protection, chained jumps, phrase alignment and panel passed");
}
