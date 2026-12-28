#pragma once

enum { FX_OFF, FX_ECHO, FX_DELAY, FX_REVERB, FX_FLANGER };
enum { FX_TYPE, FX_SCOPE, FX_DIVISION, FX_MIX, FX_FEEDBACK, FX_SEMITONES, FX_SYNC, FX_BYPASS, FX_CLOSEST };
typedef struct {
    int type, scope, division, mix, feedback, semitones, bypass;
} FXSettings;

typedef struct {
    FXSettings settings;
    int loaded, key, major, status, cached, stem_quality;
    float bpm;
    char title[256];
} FXSnapshot;

void dj_show_fx(void);
void dj_fx_snapshot(int deck, FXSnapshot *snap);
int dj_fx_set(int deck, int parameter, int value);
void dj_stem_action(int deck, int action);
void dj_fx_init(void);
int dj_fx_get(int deck, int parameter);
void dj_fx_auto_stems(int enabled);
int dj_fx_auto_enabled(void);
