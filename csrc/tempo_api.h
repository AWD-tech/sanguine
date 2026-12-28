#pragma once
#include <stdbool.h>
#include "youtube.h"

typedef struct {
    char path[DJ_STR_PATH], fingerprint[65];
    double bpm, offset, duration;
    int key, major;
    bool locked;
} TempoInfo;
bool dj_analyze_local(const char *path,TempoInfo *info);
void dj_apply_analysis(const TempoInfo *info,bool updateDecks);
void dj_queue_analysis(const char *path);
void dj_edit_tempo(const char *path);
void dj_reanalyze_path(const char *path);
