#pragma once
#include <stdint.h>

// Control writes originate on the main thread. The render callback consumes
// one coherent set per block. Source -1 is Auto, 0 is internal, 1–4 pin a deck.
enum { LiveLayers=8, LiveSteps=16 };
typedef struct {
    int source, running, step, section;
    float bpm, bar, crossfader, level;
} LiveSnapshot;
void dj_live_init(void);
void dj_live_transport(int run,int source,int bpm);
void dj_live_layer(int lane,int active,int level,int pattern,int beats);
int dj_live_default(int lane);
void dj_live_snapshot(LiveSnapshot *state);
typedef struct LiveClip LiveClip;
LiveClip *dj_live_decode(const char *path); // worker thread
void dj_live_replace(int lane,LiveClip *clip); // main thread takes ownership
void dj_open_live(void);
