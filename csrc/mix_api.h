#pragma once
#include <stdint.h>
#include "youtube.h"

enum { MIX_FADE, MIX_SWEEP, MIX_ECHO, MIX_DISSOLVE };
typedef struct {
    int loaded,playing,loading,stems,controlled,ended;
    double remaining;
    float level[4];
    uint64_t generation;
    char path[DJ_STR_PATH],title[DJ_STR_SHORT];
} MixDeck;
typedef struct {
    MixDeck deck[4];
    float balance[2][4];
    int fading, effect, side, blending;
    uint64_t takeover;
    float progress;
} MixStatus;

// Main-thread queue operations.
int dj_mix_enqueue(const char *path,const char *title,const char *artist,const char *genre);
void dj_open_mix(void);
void dj_mix_load(int di,uint64_t takeover,const char *path,const char *title,const char *artist,const char *genre);

// All controls below can be used independently of the panel.
float dj_mix_position(void);
void dj_mix_status(MixStatus *state);
void dj_mix_effect(int effect);
void dj_mix_levels(int base,int row,int column,float value);
void dj_mix_stop(void);
int dj_mix_play(int deck,uint64_t generation);
int dj_mix_begin(int source,int bars,int blend,int automatic);
