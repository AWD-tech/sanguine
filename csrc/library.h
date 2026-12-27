#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "youtube.h"

// Marker pairs hold (frame,unused), (loop in,loop out) or (BPM,first beat).
// Independent rows make concurrent edits on duplicate decks composable.
enum { LIB_HOT=0, LIB_LOOP=8, LIB_LAST=16, LIB_GRID, LIB_MAIN, LIB_SELECTED, LIB_ITEMS };
typedef struct { double a,b; } LibraryPair;
typedef struct { LibraryPair item[LIB_ITEMS]; uint32_t valid; } LibraryRecall;
typedef struct {
    char path[DJ_STR_PATH], title[DJ_STR_SHORT], artist[DJ_STR_SHORT], genre[64];
    float bpm;
    int key, major, source;
} LibraryTrack;
typedef struct {
    char id[65];
    LibraryRecall changes;
    uint64_t started;
    int deck;
    LibraryTrack track;
} LibraryEvent;
bool dj_library_next(LibraryEvent *out);
void dj_library_ack(void);
int dj_library_snapshot(LibraryTrack *tracks,int capacity);
void dj_library_reset_plays(void);
void dj_library_open(void);
void dj_library_close(void);
void dj_library_lookup(const char *id,const char *path,float bpm,int key,int major,LibraryRecall *recall);
