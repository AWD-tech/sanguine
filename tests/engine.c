// Exercise the real engine in a temporary home, without audio output or network access.
#include "../csrc/dj_engine.c"
#include <sqlite3.h>
static int failures;
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); failures++; } } while (0)

static void recording(void) {
    CHECK(dj_toggle_record() == 1);
    char first[DJ_STR_PATH];
    str_copy(first, sizeof first, G.rec_path);
    atomic_store(&G.rec_w_idx, 1024);
    CHECK(dj_toggle_record() == 0);
    CHECK(dj_toggle_record() == 1);
    CHECK(strcmp(first, G.rec_path) != 0);
    CHECK(dj_toggle_record() == 0);
    struct stat st;
    CHECK(stat(first, &st) == 0 && st.st_size == 44 + 4096);
    FILE *f = fopen(first, "rb");
    uint32_t size = 0;
    if (f) { fseek(f, 40, SEEK_SET); fread(&size, 4, 1, f); fclose(f); }
    CHECK(size == 4096);

    char *home = strdup(getenv("HOME"));
    setenv("HOME", first, 1); // A regular file cannot contain a Music folder.
    CHECK(dj_toggle_record() < 0);
    setenv("HOME", home, 1);
    free(home);
}

static void folders(void) {
    char dir[DJ_STR_PATH], path[DJ_STR_PATH];
    snprintf(dir, sizeof dir, "%s/Library/Application Support/SoFTTSeek", getenv("HOME"));
    ensure_dir(dir);
    snprintf(path, sizeof path, "%s/softtseek.db", dir);
    sqlite3 *db = NULL;
    CHECK(sqlite3_open(path, &db) == SQLITE_OK);
    CHECK(sqlite3_exec(db, "CREATE TABLE settings(key TEXT, value TEXT);"
          "INSERT INTO settings VALUES('app_settings','{\"audioDownloadPath\":\"/custom/Audio\","
          "\"downloadPath\":\"/custom\",\"sharedFolders\":[\"/shared music\"]}');", NULL,NULL,NULL) == SQLITE_OK);
    sqlite3_close(db);
    snprintf(path, sizeof path, "%s/library.db", dir);
    CHECK(sqlite3_open(path, &db) == SQLITE_OK);
    CHECK(sqlite3_exec(db, "CREATE TABLE library_settings(id, library_folder, audio_folders);"
          "INSERT INTO library_settings VALUES(1,'/library','[\"/extra\",\"/shared music\"]');", NULL,NULL,NULL) == SQLITE_OK);
    sqlite3_close(db);
    detect_softtseek_dir();
    CHECK(!strcmp(G.softtseek_dir, "/custom/Audio"));
    CHECK(!strcmp(G.softtseek_root_dir, "/custom"));
    CHECK(G.ss_extra_count == 3);
}

static void soundboard(void) {
    MiEntry first = { "Test A", "a" }, second = { "Test B", "b" };
    publish_sounds(++G.mi_request, &first, 1);
    uint64_t gen = dj_mi_snapshot();
    publish_sounds(++G.mi_request, &second, 1);
    CHECK(!strcmp(G.mi_shown[0].name, "Test A"));
    CHECK(dj_mi_snapshot() != gen && !strcmp(G.mi_shown[0].name, "Test B"));
    publish_sounds(G.mi_request - 1, &first, 1);
    dj_mi_snapshot();
    CHECK(!strcmp(G.mi_shown[0].name, "Test B"));

    PadLoadJob pad = { .pad_index=0, .request=2, .name="Current" };
    G.pad_request[1] = 2;
    finish_pad_load(&pad, calloc(512, sizeof(float)), 256);
    pad.name[0] = 'X';
    pad.request = 1;
    finish_pad_load(&pad, calloc(512, sizeof(float)), 256);
    CHECK(!strcmp(G.pads[0].name, "Current"));
    pad.request = ++G.pad_request[1];
    finish_pad_load(&pad, NULL, 0);
    CHECK(!strcmp(G.pads[0].name, "Current"));
    free(G.pads[0].pcm);

    PadLoadJob preview = { .pad_index=-1, .request=++G.pad_request[0] };
    dj_sb_stop_all();
    finish_pad_load(&preview, calloc(512, sizeof(float)), 256);
    CHECK(dj_sb_total_voices() == 0);
}

static void loads(void) {
    LoadJob old = {.deck_idx=0, .request=1}, current = {.deck_idx=0, .request=2};
    G.deck_request[0] = 2;
    G.decks[0].loading = true;
    CHECK(load_status(&current, "Loading", false));
    CHECK(!load_status(&old, "Failed", true));
    CHECK(G.decks[0].loading && !strcmp(G.decks[0].load_status, "Loading"));
    atomic_store(&G.recording, true);
    atomic_store(&G.ota_state, 2);
    dj_ota_install();
    CHECK(dj_ota_state() == 2);
    atomic_store(&G.recording, false);
    atomic_store(&G.ota_state, 3);
    CHECK(dj_toggle_record() < 0);
}

extern void mock_search(int mode);
extern int search_attempts(void);

static void search(int mode, const char *query, int expected, const char *status) {
    mock_search(mode);
    dj_yt_search(query);
    for (int i = 0; i < 300; ++i) {
        usleep(10000);
        pthread_mutex_lock(&G.data_mu);
        bool done = !G.yt_searching;
        pthread_mutex_unlock(&G.data_mu);
        if (done) break;
    }
    CHECK(!dj_yt_searching());
    CHECK(search_attempts() == expected);
    CHECK(strstr(G.yt_status, status) != NULL);
    if (mode == 0) {
        CHECK(dj_yt_count() == 1 && !strcmp(G.yt_results[0].title, "Jazz"));
        CHECK(dj_yt_dur(0) == 186);
    } else if (mode == 5) {
        CHECK(dj_yt_count() == 1 && !strcmp(G.yt_results[0].title, "Sample"));
        CHECK(!strcmp(G.yt_results[0].channel, "Test channel"));
        CHECK(!strcmp(G.yt_results[0].url, "https://www.youtube.com/watch?v=abcdefghijk"));
    } else CHECK(dj_yt_count() == 0);
}

static void youtube(void) {
    search(0, "jazz", 2, "Found 1");
    search(1, "slow", 2, "timed out");
    search(2, "empty", 1, "No YouTube results");
    search(3, "invalid", 1, "unexpected response");
    search(4, "limited", 1, "Too many");
    search(5, "https://youtu.be/abcdefghijk?t=42", 1, "Found 1");
    search(0, "JAZZ", 0, "Found 1");
}

static void render_block(void) {
    float buffer[1024]={0};
    AudioBufferList list={.mNumberBuffers=1,.mBuffers={{.mNumberChannels=2,.mDataByteSize=sizeof buffer,.mData=buffer}}};
    CHECK(audio_render_cb(NULL,NULL,NULL,0,512,&list)==noErr);
}

static void stems(AudioTrackBuf *track, Deck *left, Deck *right) {
    // Distinct constant stereo sources exercise every possible mix, including
    // exact bypass, silence and the residual melody. No model or network needed.
    for (int i=0;i<3;i++) track->parts[i]=calloc(track->frames*2,sizeof(float));
    for (int i=0;i<16;i++) {
        float value=(i%2 ? -1.f : 1.f)/32;
        track->pcm[i]=15*value;
        track->parts[0][i]=value;
        track->parts[1][i]=4*value;
        track->parts[2][i]=8*value;
    }
    track->stem_status=100;
    for(int mask=0;mask<16;mask++) {
        dj_stem_action(0,7);
        for(int j=0;j<4;j++) if(mask & (1<<j)) dj_stem_action(0,j+1);
        for(int j=0;j<250;j++) fade_stems(left);
        CHECK(dj_stem_mask(0)==mask && !dj_stem_mask(1));
        float l,r;
        sample_mix(left,track,2.5,&l,&r);
        CHECK(l==(15-mask)/32.f && r==-l);
        sample_mix(right,stem_owner(right->active),2.5,&l,&r);
        CHECK(l==15/32.f && r==-l);
    }
    dj_stem_action(0,5);
    CHECK(dj_stem_mask(0)==14);
    dj_stem_action(0,6);
    CHECK(dj_stem_mask(0)==1);
    dj_stem_action(0,6);
    CHECK(!dj_stem_mask(0));
}

static void performance(void) {
    CHECK(!dj_play_both());
    AudioTrackBuf *track=calloc(1,sizeof *track);
    atomic_init(&track->refcount,1);
    track->bpm=120;
    track->frames=120000;
    track->pcm=calloc(track->frames*2,sizeof(float));
    LoadJob job={.deck_idx=0,.request=G.deck_request[0]};
    CHECK(publish_track(&job,track,false));
    CHECK(!dj_play_both() && !dj_deck_is_playing(0));
    CHECK(dj_replace_deck(1,1,1)==1);
    Deck *left=&G.decks[0],*right=&G.decks[1];
    CHECK(right->active!=track && right->active->pcm==track->pcm);
    stems(track,left,right);
    right->active->bpm=90;
    CHECK(track->bpm==120);
    CHECK(dj_play_both()==1);
    render_block();
    CHECK(left->pos>500 && left->pos==right->pos);
    CHECK(dj_replace_deck(0,0,1)==-1);
    CHECK(dj_play_both()==2);
    CHECK(!dj_deck_is_playing(0) && !dj_deck_is_playing(1));
    CHECK(dj_perform(0,"slot",-1,1)==8);
    left->pos=20000;
    dj_perform(0,"in",0,1);
    left->pos=35000;
    dj_perform(0,"out",0,1);
    CHECK(left->loop_active && left->loop_start==20000 && left->loop_end==35000);
    dj_deck_toggle_loop(0);
    dj_perform(0,"reloop",0,1);
    CHECK(left->loop_active && left->pos==20000);
    dj_deck_toggle_loop(0);
    dj_perform(0,"tempCue",0,1);
    dj_perform(0,"nextCue",0,1);
    CHECK(left->cue_main==20000 && left->hot_cues[0]==20000);
    dj_deck_toggle_play(0);
    dj_perform(0,"reverse",0,1);
    render_block();
    CHECK(left->pos==19488);
    dj_perform(0,"reverse",0,1);
    dj_perform(0,"roll",1,1);
    for(int i=0;i<50;i++) render_block();
    CHECK(left->pos<22000 && left->fx.rolling);
    dj_perform(0,"roll",1,0);
    CHECK(!left->fx.rolling && left->pos==19488+25600);
    dj_perform(0,"censor",0,1);
    render_block();
    dj_perform(0,"censor",0,0);
    CHECK(!left->fx.censor && left->pos==19488+25600+512);
    dj_perform(0,"bend",1,1);
    CHECK(left->fx.bend>0);
    dj_perform(0,"bend",1,0);
    CHECK(!left->fx.bend);
    dj_deck_toggle_play(0);
    CHECK(dj_replace_deck(0,0,1)==1 && !dj_deck_has_track(0));
    CHECK(dj_replace_deck(1,2,1)==1 && left->active==track && left->hot_cues[0]==20000);
    CHECK(dj_replace_deck(0,0,1)==1 && dj_replace_deck(1,0,1)==1);
    track_buf_release(undo_load.track);
    undo_load.track=NULL;
    undo_load.deck=-1;
}

static void four_decks(void) {
    G.master_cur=G.master_vol=G.master_lim_gain=1.f;
    for(int i=0;i<4;i++) {
        Deck *d=&G.decks[i];
        d->gain_cur=d->gain=d->eq_low=d->eq_mid=d->eq_high=1;
        iso3_init(&d->iso);
        AudioTrackBuf *t=calloc(1,sizeof *t);
        atomic_init(&t->refcount,1);
        t->frames=96000;
        t->pcm=calloc(2*t->frames,sizeof(float));
        t->bpm=120;
        for(int j=0;j<t->frames;j++)
            t->pcm[2*j]=t->pcm[2*j+1]=.05*sin(2*PI_D*(i+1)*250*j/DJ_SAMPLE_RATE);
        LoadJob job={.deck_idx=i,.request=G.deck_request[i]};
        CHECK(publish_track(&job,t,false));
    }
    dj_set_deck_base(0);
    CHECK(dj_play_both()==1);
    dj_deck_sync(2);
    CHECK(G.decks[2].synced && G.decks[2].sync_source==0);
    dj_deck_set_pitch(0,.1f);
    CHECK(fabsf(G.decks[2].pitch-.1f)<1e-5);
    dj_deck_set_pitch(0,0);
    dj_set_deck_base(2);
    CHECK(dj_play_both()==1);
    dj_set_deck_base(1);
    CHECK(dj_deck_base()==2);
    float buffer[1024];
    AudioBufferList out={.mNumberBuffers=1,.mBuffers={{.mNumberChannels=2,.mDataByteSize=sizeof buffer,.mData=buffer}}};
    double real[4]={0},imag[4]={0};
    for (int i=0;i<48;i++) {
        CHECK(!audio_render_cb(NULL,NULL,NULL,0,512,&out));
        if(i<12) continue;
        for(int j=0;j<512;j++) {
            CHECK(isfinite(buffer[j*2]) && fabsf(buffer[j*2])<=1);
            for(int k=0;k<4;k++) {
                double phase=2*PI_D*(k+1)*250*(i*512+j)/DJ_SAMPLE_RATE;
                real[k]+=buffer[2*j]*cos(phase);
                imag[k]+=buffer[2*j]*sin(phase);
            }
        }
    }
    for(int k=0;k<4;k++) CHECK(hypot(real[k],imag[k])>80);
    CHECK(dj_play_both()==2 && dj_deck_is_playing(0) && !dj_deck_is_playing(3));
    dj_set_deck_base(0);
    CHECK(dj_play_both()==2);
    for (int i=0;i<4;i++) CHECK(dj_replace_deck(i,0,1)==1);
    track_buf_release(undo_load.track);
    undo_load.track=NULL;
    undo_load.deck=-1;
    dj_sb_set_poly(1);
    for(int i=0;i<32;i++) {
        SoundPad *pad=&G.pads[i];
        pad->pcm=calloc(512,sizeof(float));pad->frames=256;
        CHECK(dj_sb_trigger(i)==1 && dj_sb_trigger(i)==2);
    }
    CHECK(dj_sb_total_voices()==64);
    dj_sb_stop_all();
    render_block();
    for(int i=0;i<32;i++) {free(G.pads[i].pcm);G.pads[i].pcm=NULL;}
    CHECK(!dj_sb_total_voices());
}

int main(void) {
    pthread_mutex_init(&G.audio_mu, NULL);
    pthread_mutex_init(&G.data_mu, NULL);
    pthread_mutex_init(&G.ui_mu, NULL);
    four_decks();
    recording();
    folders();
    performance();
    soundboard();
    loads();
    youtube();
    if (!failures) puts("Engine tests passed");
    return failures != 0;
}
