// Exercise the native detector, scanner, deck and saved grid without devices.
#include "../csrc/dj_engine.c"
#include <assert.h>

extern void exercise_tempo_editor(const char *path);
extern void wait_for_analysis(void);
extern void reset_tempo_editor(const char *path);

static void pulses(void) {
    float x[6400]={0};
    assert(!estimate_tempo(x,6400));
    const double tempos[]={64,72,92,104.3,120,128,129.5,135,160,174,180,195};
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
}

int main(int argc,char **argv) {
    assert(argc==2);
    pulses();
    pthread_mutex_init(&G.audio_mu,NULL);
    pthread_mutex_init(&G.data_mu,NULL);
    pthread_mutex_init(&G.ui_mu,NULL);
    library_start();
    dj_lib_add_local_file(argv[1]);
    wait_for_analysis();
    assert(G.lib_count==1 && fabs(G.lib[0].bpm-135)<.1);
    uint64_t n=0;
    float *pcm=decode_file_coreaudio(argv[1],&n);
    assert(pcm);
    LoadJob job={0};
    assert(publish_track(&job,prepare_track(&job,argv[1],pcm,n),false));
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
}
