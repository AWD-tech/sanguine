// A stalled helper makes a complete download impossible until we explicitly release it.
#include "../csrc/dj_engine.c"
#include <assert.h>
static void load(int deck, const char *id) {
    dj_deck_load_youtube(deck, "https://example.invalid/test", id, "Buffer test", "Fixture");
}
int main(void) {
    pthread_mutex_init(&G.ui_mu, NULL);
    pthread_mutex_init(&G.audio_mu, NULL);
    pthread_mutex_init(&G.data_mu, NULL);
    str_copy(G.cache_dir,sizeof G.cache_dir,getenv("HOME"));
    str_copy(G.ffmpeg_path,sizeof G.ffmpeg_path,getenv("FFMPEG"));
    snprintf(G.yt_dlp_path,sizeof G.yt_dlp_path,"%s/helper",getenv("HOME"));
    load(0, "abcdefghijk");
    for(int i=0;i<300 && !dj_deck_has_track(0);i++) usleep(10000);
    bool early = dj_deck_has_track(0) && dj_deck_is_loading(0);
    fprintf(stderr,"Before download completion: %.2f seconds playable\n", dj_deck_dur_sec(0));
    if(early) {
        dj_deck_toggle_play(0);
        dj_deck_hot_cue(0,0,0);
    }
    close(creat("finish",0600));
    for(int i=0;i<500 && dj_deck_is_loading(0);i++) usleep(10000);
    assert(early);
    assert(!dj_deck_is_loading(0) && dj_deck_dur_sec(0)>44);
    assert(dj_deck_is_playing(0) && dj_deck_hot_cue_norm(0,0)>=0);
    // Replacing a stalled request cancels the helper and never caches partial bytes.
    unlink("finish");
    unlink("began");
    load(1, "cancelled01");
    for(int i=0;i<200 && access("began",F_OK);i++) usleep(10000);
    assert(access("began",F_OK)==0);
    unlink("helper");
    load(1, "abcdefghijk");
    for(int i=0;i<500 && dj_deck_is_loading(1);i++) usleep(10000);
    assert(dj_deck_has_track(1) && dj_deck_dur_sec(1)>44);
    usleep(300000);
    assert(access("yt/cancelled01.m4a",F_OK)!=0);
    DIR *dir=opendir("yt");
    assert(dir);
    struct dirent *entry;
    while((entry=readdir(dir))) assert(strncmp(entry->d_name,"cancelled01",11));
    closedir(dir);
    puts("PASS early playback, cue preservation, cancellation and cached reload");
}
