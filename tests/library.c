// Engine integration without devices, existing user data or network access.
#include "../csrc/dj_engine.c"
#include <assert.h>

extern void test_library_ui(void);

static AudioTrackBuf *load_track(int di, const char *file, float tone) {
    AudioTrackBuf *tb=calloc(1,sizeof *tb);
    atomic_init(&tb->refcount,1);
    tb->bpm=72;
    tb->camelot_num=8;
    tb->frames=48000*6;
    tb->pcm=calloc(tb->frames*2,sizeof(float));
    for (int i=0;i<tb->frames;i++) tb->pcm[2*i]=tb->pcm[2*i+1]=tone*sinf(i*0.05);
    str_copy(tb->path,sizeof tb->path,file);
    str_copy(tb->title,sizeof tb->title,"Track one");
    str_copy(tb->artist,sizeof tb->artist,"Test artist");
    str_copy(tb->genre,sizeof tb->genre,"House");
    LoadJob job={.deck_idx=di,.request=G.deck_request[di]};
    assert(publish_track(&job,tb,false));
    return tb;
}

// Exercise the real render callback into an in-memory split-cue buffer.
static void render_set(int di) {
    Deck *d=&G.decks[di];
    float out[1024];
    AudioBufferList list={.mNumberBuffers=1,.mBuffers={{2,sizeof out,out}}};
    d->gain=d->gain_cur=1;
    d->eq_low=d->eq_mid=d->eq_high=1;
    iso3_init(&d->iso);
    G.master_vol=G.master_cur=G.master_lim_gain=1;
    G.xf_cur=G.crossfader=(di%2 ? -1 : 1);
    booth.mode=BoothSplit;
    dj_cue_toggle(di);
    dj_deck_toggle_play(di);
    double headphone=0;
    for (int i=0;i<120;i++) {
        assert(audio_render_cb(NULL,NULL,NULL,0,512,&list)==noErr);
        for (int n=1;n<1024;n+=2) headphone+=fabs(out[n]);
    }
    assert(headphone>0 && !library_decks[di].logged);
    G.crossfader=0;
    for (int i=0;i<150;i++) assert(audio_render_cb(NULL,NULL,NULL,0,512,&list)==noErr);
    assert(library_decks[di].logged);
    dj_deck_toggle_play(di);
    dj_cue_toggle(di);
}

static void buffer_markers(void) {
    str_copy(G.cache_dir,sizeof G.cache_dir,"/test-cache");
    const char *path="/test-cache/partial.wav";
    Deck *d=&G.decks[0];
    load_track(0,path,.22);
    d->pos=210000;
    dj_deck_hot_cue(0,5,0);
    LoadJob job={.deck_idx=0,.request=G.deck_request[0]};
    for (int pass=1;pass<=2;pass++) {
        AudioTrackBuf *tb=calloc(1,sizeof *tb);
        atomic_init(&tb->refcount,1);
        str_copy(tb->path,sizeof tb->path,path);
        tb->frames=48000*3*pass;
        tb->pcm=calloc(tb->frames*2,sizeof(float));
        assert(publish_track(&job,tb,pass==1));
        if (pass==1) {
            assert(d->hot_cues[5]<0);
            d->pos=25000;
            dj_deck_hot_cue(0,3,0);
        }
    }
    assert(d->hot_cues[5]==210000 && d->hot_cues[3]==25000 && d->pos==25000);
    load_track(0,path,.22);
    assert(d->hot_cues[5]==210000 && d->hot_cues[3]==25000);
}

int main(void) {
    pthread_mutex_init(&G.audio_mu,NULL);
    pthread_mutex_init(&G.data_mu,NULL);
    pthread_mutex_init(&G.ui_mu,NULL);
    library_start();
    for (int d=0;d<4;d++) assert(!dj_deck_has_track(d));
    load_track(3,"/demo/a.wav",.22);
    Deck *d=&G.decks[3];
    d->pos=4200;
    dj_deck_hot_cue(3,1,0);
    dj_deck_set_first_beat(3);
    dj_deck_scale_bpm(3,2);
    d->pos=4800;
    dj_perform(3,"slot",3,1);
    dj_perform(3,"in",0,1);
    d->pos=53000;
    dj_perform(3,"out",0,1);
    dj_perform(3,"tempCue",0,1);
    render_set(3);
    load_track(3,"/demo/b.wav",.32);
    assert(d->hot_cues[1]==-1 && !d->fx.ends[3] && !d->grid_edited);
    library_stop();
    library_start();
    load_track(3,"/demo/renamed.wav",.22);
    assert(d->hot_cues[1]==4200 && d->active->bpm==144 && d->grid_edited);
    assert(fabs(d->active->first_beat_sec*48000-4200)<.01);
    assert(d->fx.slot==3 && d->fx.starts[3]==4800 && d->fx.ends[3]==53000);
    assert(!d->loop_active && d->cue_main==53000);
    assert(dj_replace_deck(2,1,1)==1);
    assert(G.decks[2].fx.ends[3]==53000 && G.decks[2].grid_edited);
    assert(dj_replace_deck(3,0,1)==1);
    assert(dj_replace_deck(3,2,1)==1 && d->fx.slot==3 && d->fx.ends[3]==53000);
    dj_perform(3,"reloop",0,1);
    assert(d->loop_active && d->pos==4800 && d->loop_end==53000);
    dj_deck_hot_cue(3,1,1);
    // Edits from two decks must merge by marker.
    load_track(1,"/demo/a.wav",.22);
    G.decks[1].pos=7700;
    dj_deck_hot_cue(1,4,0);
    d->pos=12000;
    dj_deck_hot_cue(3,7,0);
    load_track(2,"/demo/a.wav",.22);
    assert(G.decks[2].hot_cues[1]<0 && G.decks[2].hot_cues[4]==7700 && G.decks[2].hot_cues[7]==12000);
    render_set(2);
    G.lib_count=3;
    for(int i=0;i<G.lib_count;i++) {
        LibraryEntry *e=&G.lib[i];
        str_copy(e->path,sizeof e->path,i==0 ? "/demo/a.wav":i==1?"/demo/b.wav":"/demo/c.wav");
        str_copy(e->title,sizeof e->title,i==0?"Track one":i==1?"Track two":"Track three");
        str_copy(e->artist,sizeof e->artist,i==0?"Test artist":"Artist");
        str_copy(e->genre,sizeof e->genre,i==0?"House":"Garage");
        e->bpm=110;
        e->source=i==0?0:1;
    }
    buffer_markers();
    test_library_ui();
    library_stop();
    puts("PASS marker reload, multi-deck edits, loops, grids, smart crates, master-only play history, CSV");
}
