#pragma once
#include <stdbool.h>
#include <stdint.h>

#define DJ_STR_SHORT 128
#define DJ_STR_PATH 512

typedef struct {
    char title[DJ_STR_SHORT];
    char channel[DJ_STR_SHORT];
    char url[DJ_STR_PATH];
    char id[32];
    float duration_sec;
} YtEntry;

bool dj_yt_current(uint64_t generation);
int dj_search_metadata(const char *query, uint64_t generation, YtEntry *items, int limit,
                       const char **status);
