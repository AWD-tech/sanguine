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

int main(void) {
    pthread_mutex_init(&G.audio_mu, NULL);
    pthread_mutex_init(&G.data_mu, NULL);
    pthread_mutex_init(&G.ui_mu, NULL);
    recording();
    folders();
    soundboard();
    loads();
    if (!failures) puts("Engine tests passed");
    return failures != 0;
}
