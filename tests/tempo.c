// Exercise the native detector, scanner, deck and saved grid without devices.
#include "../csrc/dj_engine.c"
#include <assert.h>

extern void exercise_tempo_editor(const char *path);
extern void wait_for_analysis(void);
extern void reset_tempo_editor(const char *path);

static void pulses(void) {
    float x[6400]={0};
    assert(!estimate_tempo(x,6400));
    const double tempos[]={60,61,64,67.5,72,78,85,92,104.3,120,128,129.5,135,160,174,180,195};
    for (int i=0;i<sizeof tempos/sizeof *tempos;i++) {
        double period=12000/tempos[i];
        memset(x,0,sizeof x);
        for (int b=0;round(b*period)<6400;b++) {
            x[(int)round(b*period)]=b%4==0?1:b%2==0?.8:.6;
            int off=(int)round((b+.5)*period);
            if (off<6400) x[off]=.28;
        }
        float detected=estimate_tempo(x,6400);
        if (fabs(detected-tempos[i])>.1)
            fprintf(stderr,"Expected %.2f BPM, got %.2f\n",tempos[i],detected);
        assert(fabs(detected-tempos[i])<=.1);
    }

    // Loud accents every other beat, softer intervening beats and hats.
    // The same slow accent rate without the hats is covered above.
    const double backbeats[]={120,122,128,135,143,149.5,156,160};
    for (int i=0;i<sizeof backbeats/sizeof *backbeats;i++) {
        double period=12000/backbeats[i];
        memset(x,0,sizeof x);
        for (int b=0;round(b*period)<6400;b++) {
            x[(int)round(b*period)]=b%2?.29f:1;
            int off=(int)round((b+.5)*period);
            if (off<6400) x[off]=b%2?.32f:.20f;
        }
        float detected=estimate_tempo(x,6400);
        if (fabs(detected-backbeats[i])>.1)
            fprintf(stderr,"Backbeat expected %.2f BPM, got %.2f\n",backbeats[i],detected);
        assert(fabs(detected-backbeats[i])<=.1);
    }
}

static AudioTrackBuf *preview(int seconds,float bpm) {
    AudioTrackBuf *tb=calloc(1,sizeof *tb);
    assert(tb);
    atomic_init(&tb->refcount,1);
    tb->frames=seconds*DJ_SAMPLE_RATE;
    tb->bpm=bpm;
    return tb;
}

static void buffered_grids(void) {
    LoadJob manual={.deck_idx=2,.is_youtube=true,.manual_bpm=126.5f,.manual_key=9,.manual_major=1};
    assert(publish_track(&manual,preview(6,63),true));
    assert(publish_track(&manual,preview(120,63),false));
    assert(dj_deck_bpm(2)==126.5 && dj_deck_camelot_num(2)==9 && dj_deck_camelot_maj(2)==1);
    LoadJob job={.deck_idx=1,.is_youtube=true};
    Deck *d=&G.decks[1];
    assert(publish_track(&job,preview(6,81),true));
    assert(dj_deck_bpm(1)==0 && dj_deck_has_track(1));
    dj_deck_toggle_play(1);
    assert(publish_track(&job,preview(12,61),true));
    assert(dj_deck_bpm(1)==61);
    d->pos=48000;
    assert(publish_track(&job,preview(125,122),false));
    assert(dj_deck_bpm(1)==122 && d->playing && d->pos==48000);
    G.decks[2].synced=true;
    G.decks[2].sync_source=1;
    assert(publish_track(&job,preview(126,124),false));
    assert(dj_deck_bpm(1)==122);
    G.decks[2].synced=false;
    sync_deck_atomics(d);
    assert(dj_deck_bpm(1)==124 && d->playing && d->pos==48000);
    d->grid_edited=true;
    d->active->bpm=123;
    assert(publish_track(&job,preview(126,122),false));
    assert(dj_deck_bpm(1)==123);
}

int main(int argc,char **argv) {
    assert(argc==2);
    pulses();
    pthread_mutex_init(&G.audio_mu,NULL);
    pthread_mutex_init(&G.data_mu,NULL);
    pthread_mutex_init(&G.ui_mu,NULL);
    buffered_grids();
    library_start();
    dj_lib_add_local_file(argv[1]);
    wait_for_analysis();
    assert(G.lib_count==1 && fabs(G.lib[0].bpm-135)<.1);
    uint64_t n=0;
    float *pcm=decode_file_coreaudio(argv[1],&n);
    assert(pcm);
    LoadJob job={0};
    assert(publish_track(&job,prepare_track(&job,argv[1],pcm,n),false));
    // A matching half-tempo tag can settle the octave. An unrelated
    // number in a filename must not override the measurement.
    const char *names[]={"loop-67.5BPM.wav","loop-99bpm.wav"};
    const double expected[]={67.5,135};
    for (int i=0;i<2;i++) {
        pcm=decode_file_coreaudio(argv[1],&n);
        assert(pcm);
        AudioTrackBuf *tagged=prepare_track(&job,names[i],pcm,n);
        assert(tagged && fabs(tagged->bpm-expected[i])<.1);
        track_buf_release(tagged);
    }
    exercise_tempo_editor(argv[1]);
    assert(G.decks[0].grid_edited && fabs(dj_deck_bpm(0)-132.25)<.001);
    assert(fabs(G.decks[0].active->first_beat_sec-.25)<.001);
    dj_reanalyze_path(argv[1]);
    wait_for_analysis();
    assert(fabs(G.lib[0].bpm-132.25)<.001);
    library_stop();
    library_start();
    G.lib_count=0;
    dj_lib_add_local_file(argv[1]);
    wait_for_analysis();
    assert(fabs(G.lib[0].bpm-132.25)<.001);
    reset_tempo_editor(argv[1]);
    assert(fabs(G.lib[0].bpm-135)<.1 && !G.decks[0].grid_edited);
    library_stop();
    puts("PASS tempo detection, keyboard editing, grid persistence, reanalysis protection and reset");
    return 0;
}
