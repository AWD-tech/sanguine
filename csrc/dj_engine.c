#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <CoreServices/CoreServices.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <mach-o/dyld.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DJ_APP_VERSION "0.2.3"
#define DJ_ENV_BLOCK 64
#define DJ_MAX_SPOTIFY 256
#define DJ_OTA_MANIFEST_URL "https://raw.githubusercontent.com/AWD-tech/sanguine/main/ota/manifest.json"
#define DJ_OTA_RELEASES_API "https://api.github.com/repos/AWD-tech/sanguine/releases/latest"

#define DJ_SAMPLE_RATE 48000
#define DJ_WAVE_BINS 8192
#define DJ_MAX_TRANSIENTS 4096
#define DJ_MAX_CUES 8
#define DJ_MAX_PADS 8
#define DJ_MAX_VOICES 64
#define DJ_MAX_TRACKS 4096
#define DJ_MAX_YT_RESULTS 16
#define DJ_MAX_MI_RESULTS 16
#define DJ_STR_SHORT 128
#define DJ_STR_PATH 512
#define DJ_REC_RING_FRAMES 131072
#define DJ_LIM_LOOKAHEAD 64
#define PI_F 3.14159265358979323846f
#define PI_D 3.14159265358979323846

/* Lock-free atomic float/double bitwise helpers (zero mutex contention with CoreAudio RT thread!) */
static inline void atomic_store_f64(_Atomic uint64_t *dst, double v) {
    uint64_t u;
    memcpy(&u, &v, sizeof(u));
    atomic_store_explicit(dst, u, memory_order_relaxed);
}
static inline double atomic_load_f64(const _Atomic uint64_t *src) {
    uint64_t u = atomic_load_explicit((_Atomic uint64_t *)src, memory_order_relaxed);
    double v;
    memcpy(&v, &u, sizeof(v));
    return v;
}
static inline void atomic_store_f32(_Atomic uint32_t *dst, float v) {
    uint32_t u;
    memcpy(&u, &v, sizeof(u));
    atomic_store_explicit(dst, u, memory_order_relaxed);
}
static inline float atomic_load_f32(const _Atomic uint32_t *src) {
    uint32_t u = atomic_load_explicit((_Atomic uint32_t *)src, memory_order_relaxed);
    float v;
    memcpy(&v, &u, sizeof(v));
    return v;
}

/* -------------------- Biquad Filters (LP, HP, BP, All-Pass, Resonant SVF) -------------------- */
typedef struct {
    float b0, b1, b2, a1, a2;
    float z1_l, z2_l, z1_r, z2_r;
} Biquad;

static void biquad_lp(Biquad *q, float freq, float Q) {
    float w0 = 2.0f * PI_F * freq / (float)DJ_SAMPLE_RATE;
    float cw = cosf(w0), sw = sinf(w0);
    float alpha = sw / (2.0f * Q);
    float b0 = (1.0f - cw) * 0.5f;
    float b1 = 1.0f - cw;
    float b2 = (1.0f - cw) * 0.5f;
    float a0 = 1.0f + alpha;
    float a1 = -2.0f * cw;
    float a2 = 1.0f - alpha;
    q->b0 = b0 / a0; q->b1 = b1 / a0; q->b2 = b2 / a0;
    q->a1 = a1 / a0; q->a2 = a2 / a0;
}

static void biquad_hp(Biquad *q, float freq, float Q) {
    float w0 = 2.0f * PI_F * freq / (float)DJ_SAMPLE_RATE;
    float cw = cosf(w0), sw = sinf(w0);
    float alpha = sw / (2.0f * Q);
    float b0 = (1.0f + cw) * 0.5f;
    float b1 = -(1.0f + cw);
    float b2 = (1.0f + cw) * 0.5f;
    float a0 = 1.0f + alpha;
    float a1 = -2.0f * cw;
    float a2 = 1.0f - alpha;
    q->b0 = b0 / a0; q->b1 = b1 / a0; q->b2 = b2 / a0;
    q->a1 = a1 / a0; q->a2 = a2 / a0;
}

static void biquad_bp(Biquad *q, float freq, float Q) {
    float w0 = 2.0f * PI_F * freq / (float)DJ_SAMPLE_RATE;
    float cw = cosf(w0), sw = sinf(w0);
    float alpha = sw / (2.0f * Q);
    float b0 = alpha;
    float b1 = 0.0f;
    float b2 = -alpha;
    float a0 = 1.0f + alpha;
    float a1 = -2.0f * cw;
    float a2 = 1.0f - alpha;
    q->b0 = b0 / a0; q->b1 = b1 / a0; q->b2 = b2 / a0;
    q->a1 = a1 / a0; q->a2 = a2 / a0;
}

/* 2nd-order all-pass matching LR4 2500 Hz phase response for exact 0.000 dB flat unity sum */
static void biquad_ap(Biquad *q, float freq, float Q) {
    float w0 = 2.0f * PI_F * freq / (float)DJ_SAMPLE_RATE;
    float cw = cosf(w0), sw = sinf(w0);
    float alpha = sw / (2.0f * Q);
    float a0 = 1.0f + alpha;
    float a1 = -2.0f * cw;
    float a2 = 1.0f - alpha;
    q->b0 = a2 / a0;
    q->b1 = a1 / a0;
    q->b2 = 1.0f;
    q->a1 = a1 / a0;
    q->a2 = a2 / a0;
}

static inline void biquad_proc_stereo(Biquad *q, float xl, float xr, float *yl_out, float *yr_out) {
    float yl = q->b0 * xl + q->z1_l;
    q->z1_l = q->b1 * xl - q->a1 * yl + q->z2_l;
    q->z2_l = q->b2 * xl - q->a2 * yl;
    float yr = q->b0 * xr + q->z1_r;
    q->z1_r = q->b1 * xr - q->a1 * yr + q->z2_r;
    q->z2_r = q->b2 * xr - q->a2 * yr;
    *yl_out = yl;
    *yr_out = yr;
}

static inline float biquad_proc_mono(Biquad *q, float x) {
    float y = q->b0 * x + q->z1_l;
    q->z1_l = q->b1 * x - q->a1 * y + q->z2_l;
    q->z2_l = q->b2 * x - q->a2 * y;
    return y;
}

/* Phase-Compensated 3-Band Linkwitz-Riley 4th-Order (LR4) Isolator */
typedef struct {
    Biquad lp250_a, lp250_b, ap2500;
    Biquad hp250_a, hp250_b;
    Biquad lp2500_a, lp2500_b;
    Biquad hp2500_a, hp2500_b;
    float g_low_cur, g_mid_cur, g_high_cur;
} Iso3Band;

static void iso3_init(Iso3Band *iso) {
    memset(iso, 0, sizeof(*iso));
    const float q_bw = 0.70710678f;
    biquad_lp(&iso->lp250_a, 250.0f, q_bw);
    biquad_lp(&iso->lp250_b, 250.0f, q_bw);
    biquad_ap(&iso->ap2500, 2500.0f, q_bw);
    biquad_hp(&iso->hp250_a, 250.0f, q_bw);
    biquad_hp(&iso->hp250_b, 250.0f, q_bw);
    biquad_lp(&iso->lp2500_a, 2500.0f, q_bw);
    biquad_lp(&iso->lp2500_b, 2500.0f, q_bw);
    biquad_hp(&iso->hp2500_a, 2500.0f, q_bw);
    biquad_hp(&iso->hp2500_b, 2500.0f, q_bw);
    iso->g_low_cur = 1.0f;
    iso->g_mid_cur = 1.0f;
    iso->g_high_cur = 1.0f;
}

static inline float eq_val_to_gain(float val, bool killed) {
    if (killed || val <= 0.001f) return 0.0f;
    if (val <= 1.0f) return val * val;
    return powf(10.0f, ((val - 1.0f) * 6.0f) / 20.0f);
}

static inline void iso3_process(Iso3Band *iso, float xl, float xr,
                                float tgt_l, float tgt_m, float tgt_h,
                                float *out_l, float *out_r) {
    iso->g_low_cur += (tgt_l - iso->g_low_cur) * 0.0045f;
    iso->g_mid_cur += (tgt_m - iso->g_mid_cur) * 0.0045f;
    iso->g_high_cur += (tgt_h - iso->g_high_cur) * 0.0045f;

    float t1l, t1r, low_raw_l, low_raw_r, low_l, low_r;
    biquad_proc_stereo(&iso->lp250_a, xl, xr, &t1l, &t1r);
    biquad_proc_stereo(&iso->lp250_b, t1l, t1r, &low_raw_l, &low_raw_r);
    biquad_proc_stereo(&iso->ap2500, low_raw_l, low_raw_r, &low_l, &low_r);

    float r1l, r1r, rest_l, rest_r;
    biquad_proc_stereo(&iso->hp250_a, xl, xr, &r1l, &r1r);
    biquad_proc_stereo(&iso->hp250_b, r1l, r1r, &rest_l, &rest_r);

    float m1l, m1r, mid_l, mid_r;
    biquad_proc_stereo(&iso->lp2500_a, rest_l, rest_r, &m1l, &m1r);
    biquad_proc_stereo(&iso->lp2500_b, m1l, m1r, &mid_l, &mid_r);

    float h1l, h1r, high_l, high_r;
    biquad_proc_stereo(&iso->hp2500_a, rest_l, rest_r, &h1l, &h1r);
    biquad_proc_stereo(&iso->hp2500_b, h1l, h1r, &high_l, &high_r);

    *out_l = low_l * iso->g_low_cur + mid_l * iso->g_mid_cur + high_l * iso->g_high_cur;
    *out_r = low_r * iso->g_low_cur + mid_r * iso->g_mid_cur + high_r * iso->g_high_cur;
}

/* Unconditionally Stable Cytomic TPT/ZDF Bipolar Channel Color Filter (-1 = LPF, 0 = bypass, +1 = HPF) */
typedef struct {
    float ic1_l, ic2_l, ic1_r, ic2_r;
    float val_cur;
} ColorFilter;

static inline void color_filter_process(ColorFilter *cf, float target_val, float *l, float *r) {
    cf->val_cur += (target_val - cf->val_cur) * 0.012f;
    float v = cf->val_cur;
    float av = fabsf(v);
    if (av < 0.004f) {
        cf->ic1_l = cf->ic2_l = 0.0f;
        cf->ic1_r = cf->ic2_r = 0.0f;
        return;
    }
    float xl = *l, xr = *r;
    float freq;
    if (v < 0.0f) {
        /* LPF sweep: 0 -> 18 kHz, -1 -> 80 Hz */
        float t = 1.0f + v;
        freq = 80.0f * powf(225.0f, t);
    } else {
        /* HPF sweep: 0 -> 35 Hz, +1 -> 10.5 kHz */
        freq = 35.0f * powf(300.0f, v);
    }
    if (freq < 25.0f) freq = 25.0f;
    if (freq > 18000.0f) freq = 18000.0f;

    float g = tanf(PI_F * freq / (float)DJ_SAMPLE_RATE);
    const float k = 0.68f; /* musical Pioneer/Serato club resonance (~1.47 Q) */
    float a1 = 1.0f / (1.0f + g * (g + k));
    float a2 = g * a1;
    float a3 = g * a2;

    float v3l = xl - cf->ic2_l;
    float v1l = a1 * cf->ic1_l + a2 * v3l;
    float v2l = cf->ic2_l + a2 * cf->ic1_l + a3 * v3l;
    cf->ic1_l = 2.0f * v1l - cf->ic1_l;
    cf->ic2_l = 2.0f * v2l - cf->ic2_l;
    float flt_l = (v < 0.0f) ? v2l : (xl - k * v1l - v2l);

    float v3r = xr - cf->ic2_r;
    float v1r = a1 * cf->ic1_r + a2 * v3r;
    float v2r = cf->ic2_r + a2 * cf->ic1_r + a3 * v3r;
    cf->ic1_r = 2.0f * v1r - cf->ic1_r;
    cf->ic2_r = 2.0f * v2r - cf->ic2_r;
    float flt_r = (v < 0.0f) ? v2r : (xr - k * v1r - v2r);

    float wet = fminf(1.0f, (av - 0.004f) * 18.0f);
    *l = xl + (flt_l - xl) * wet;
    *r = xr + (flt_r - xr) * wet;
}

/* Cubic Hermite 4-point interpolation */
static inline float hermite4(float y0, float y1, float y2, float y3, float t) {
    float c0 = y1;
    float c1 = 0.5f * (y2 - y0);
    float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + c0;
}

static inline void sample_hermite_stereo(const float *p, uint64_t frames, double pos, float *l_out, float *r_out) {
    if (pos < 0.0) pos = 0.0;
    if (pos >= (double)(frames - 2)) pos = (double)(frames - 2);
    uint64_t idx = (uint64_t)pos;
    float frac = (float)(pos - (double)idx);
    uint64_t i0 = idx > 0 ? idx - 1 : 0;
    uint64_t i1 = idx;
    uint64_t i2 = idx + 1 < frames ? idx + 1 : frames - 1;
    uint64_t i3 = idx + 2 < frames ? idx + 2 : frames - 1;
    *l_out = hermite4(p[i0 * 2], p[i1 * 2], p[i2 * 2], p[i3 * 2], frac);
    *r_out = hermite4(p[i0 * 2 + 1], p[i1 * 2 + 1], p[i2 * 2 + 1], p[i3 * 2 + 1], frac);
}

/* -------------------- Data Structures (Refcounted AudioTrackBuf for Lock-Free 60fps Waveforms!) -------------------- */
typedef struct {
    _Atomic int32_t refcount;
    float *pcm;
    uint64_t frames;
    uint64_t generation;
    float norm_peak;      /* 99.5th percentile peak for PCM-direct scrolling rendering */
    float bpm;            /* 0.01 BPM internal precision */
    float first_beat_sec;
    int32_t camelot_num;
    int32_t camelot_maj;
    char title[DJ_STR_SHORT];
    char artist[DJ_STR_SHORT];
    char genre[64];
    char path[DJ_STR_PATH];
    uint8_t wave_peak[DJ_WAVE_BINS];
    uint8_t wave_rms[DJ_WAVE_BINS];
    uint8_t wave_low[DJ_WAVE_BINS];
    uint8_t wave_mid[DJ_WAVE_BINS];
    uint8_t wave_high[DJ_WAVE_BINS];
    uint8_t wave_trans[DJ_WAVE_BINS];
    uint64_t transients[DJ_MAX_TRANSIENTS];
    uint8_t trans_strength[DJ_MAX_TRANSIENTS];
    int32_t transient_count;
    float *env_pk64;      /* Exact 64-frame max peak mipmap (zero sample-skip shimmer!) */
    float *env_sq64;      /* Exact 64-frame sum-of-squares mipmap */
    uint64_t env_blocks;
} AudioTrackBuf;

static void track_buf_retain(AudioTrackBuf *tb) {
    if (tb) atomic_fetch_add_explicit(&tb->refcount, 1, memory_order_relaxed);
}

static void track_buf_release(AudioTrackBuf *tb) {
    if (!tb) return;
    if (atomic_fetch_sub_explicit(&tb->refcount, 1, memory_order_acq_rel) == 1) {
        free(tb->env_pk64);
        free(tb->env_sq64);
        free(tb->pcm);
        free(tb);
    }
}

typedef struct {
    AudioTrackBuf *active;
    AudioTrackBuf *ui_active; /* Retained mirror for ui_mu (zero audio_mu locks from UI/waveforms!) */
    bool playing;
    bool loading;
    double pos;
    float pitch;          /* -0.50 .. +0.50 */
    float nudge;
    bool synced;
    bool key_lock;

    /* WSOLA cross-correlated dual-grain Hann OLA key-lock state */
    double kl_grain_phase;
    double kl_read_a;
    double kl_read_b;
    float kl_corr_a;
    float kl_corr_b;
    bool kl_inited;
    bool kl_was_active;

    /* 5 ms micro-crossfade state */
    double xfade_pos;
    int32_t xfade_rem;
    double xfade_rate;

    /* Critically damped vinyl scrub state */
    bool scrub_active;
    bool scrub_was_playing;
    double scrub_origin;
    double scrub_target;
    double scrub_vel;
    float scrub_env;
    float aa_l, aa_r;
    bool quantize_snap;

    float gain;
    float gain_cur;
    float eq_low, eq_mid, eq_high;
    bool kill_low, kill_mid, kill_high;
    float filter_val;     /* -1.0 (LPF) .. 0.0 (OFF) .. +1.0 (HPF) */
    Iso3Band iso;
    ColorFilter color_flt;

    double cue_main;
    double hot_cues[DJ_MAX_CUES];
    bool loop_active;
    int32_t loop_beats;
    double loop_start;
    double loop_end;
    float vu_l, vu_r;
    float vu_raw_l, vu_raw_r;
    char load_status[DJ_STR_SHORT];

    /* Wait-free atomic UI read mirrors (updated inside audio_mu & setters) */
    _Atomic bool a_playing;
    _Atomic bool a_loading;
    _Atomic bool a_has_track;
    _Atomic bool a_snap;
    _Atomic bool a_synced;
    _Atomic bool a_key_lock;
    _Atomic bool a_loop_active;
    _Atomic int32_t a_loop_beats;
    _Atomic uint64_t a_wave_gen;
    _Atomic uint64_t a_pos_frames;
    _Atomic uint64_t a_pos_ns;
    _Atomic uint32_t a_play_rate;
    _Atomic uint64_t a_dur_frames;
    _Atomic uint32_t a_bpm;
    _Atomic uint32_t a_first_beat_sec;
    _Atomic uint64_t a_loop_start_frames;
    _Atomic uint64_t a_loop_end_frames;
    _Atomic int32_t a_cam_num;
    _Atomic int32_t a_cam_maj;
    _Atomic uint32_t a_pitch;
    _Atomic uint32_t a_gain;
    _Atomic uint32_t a_filter;
    _Atomic uint32_t a_eq_low;
    _Atomic uint32_t a_eq_mid;
    _Atomic uint32_t a_eq_high;
    _Atomic bool a_kill_low;
    _Atomic bool a_kill_mid;
    _Atomic bool a_kill_high;
    _Atomic uint32_t a_vu_l;
    _Atomic uint32_t a_vu_r;
    _Atomic uint64_t a_hot_cues[DJ_MAX_CUES];
} Deck;

typedef struct {
    float *pcm;
    uint64_t frames;
    float volume;
    float vol_cur;
    char name[DJ_STR_SHORT];
    char url[DJ_STR_PATH];
    bool loading;
    uint32_t active_voices;
    _Atomic bool a_loading;
    _Atomic uint32_t a_active_voices;
    _Atomic uint32_t a_volume;
} SoundPad;

typedef struct {
    bool active;
    bool fading_out;
    bool counted;         /* true while counted in active_voices (cleared immediately on fade!) */
    float fade_gain;
    int32_t pad_index;    /* -1 = MyInstants preview voice */
    double pos;
    float *pcm;
    uint64_t frames;
    uint64_t start_seq;
} PolyVoice;

typedef struct {
    char title[DJ_STR_SHORT];
    char artist[DJ_STR_SHORT];
    char genre[64];
    char path[DJ_STR_PATH];
    int32_t source;
    float duration_sec;
    float bpm;
    int32_t camelot_num;
    int32_t camelot_maj;
} LibraryEntry;

typedef struct {
    char title[DJ_STR_SHORT];
    char channel[DJ_STR_SHORT];
    char url[DJ_STR_PATH];
    char id[32];
    float duration_sec;
} YtEntry;

typedef struct {
    char name[DJ_STR_SHORT];
    char mp3_url[DJ_STR_PATH];
} MiEntry;

typedef struct {
    char title[DJ_STR_SHORT];
    char artist[DJ_STR_SHORT];
    char album[DJ_STR_SHORT];
    char uri[DJ_STR_PATH];
    char local_path[DJ_STR_PATH];
    float duration_sec;
} SpotifyEntry;

#define DJ_YT_CACHE_CAP 8
typedef struct {
    char query[256];
    YtEntry items[DJ_MAX_YT_RESULTS];
    int32_t count;
} YtCacheSlot;

typedef struct {
    pthread_mutex_t audio_mu;
    pthread_mutex_t ui_mu;
    pthread_mutex_t data_mu;
    pthread_mutex_t watch_mu;
    pthread_cond_t watch_cv;
    AudioUnit output_unit;
    bool audio_running;

    Deck decks[2];
    float crossfader;
    float xf_cur;
    int32_t xf_curve;
    float master_vol;
    float master_cur;
    /* 64-sample transparent lookahead peak limiter with sliding window peak hold */
    float lim_buf_l[DJ_LIM_LOOKAHEAD];
    float lim_buf_r[DJ_LIM_LOOKAHEAD];
    float lim_peak_buf[DJ_LIM_LOOKAHEAD];
    uint32_t lim_idx;
    float master_lim_gain;

    float sb_master_vol;
    float sb_master_cur;
    bool sb_polyphonic;
    float master_vu_l, master_vu_r;
    float master_raw_l, master_raw_r;
    _Atomic uint32_t a_master_vu_l;
    _Atomic uint32_t a_master_vu_r;
    _Atomic int32_t a_xf_curve;
    _Atomic bool a_sb_poly;
    _Atomic uint32_t a_sb_total_voices;

    SoundPad pads[DJ_MAX_PADS];
    PolyVoice voices[DJ_MAX_VOICES];
    uint64_t voice_seq;
    float *preview_pcm;
    uint64_t preview_frames;
    uint32_t preview_active_voices;

    _Atomic bool recording;
    _Atomic bool rec_thread_run;
    pthread_t rec_thread;
    FILE *rec_fp;
    _Atomic uint64_t rec_frames;
    int16_t rec_ring[DJ_REC_RING_FRAMES * 2];
    _Atomic uint32_t rec_w_idx;
    _Atomic uint32_t rec_r_idx;
    char rec_path[DJ_STR_PATH];
    char last_rec_path[DJ_STR_PATH];

    LibraryEntry lib[DJ_MAX_TRACKS];
    int32_t lib_count;
    bool lib_scanning;
    _Atomic uint64_t lib_gen;
    _Atomic bool watcher_run;
    _Atomic bool force_resync;
    pthread_t watcher_thread;
    pthread_t fs_thread;
    CFRunLoopRef fs_runloop;

    YtEntry yt_results[DJ_MAX_YT_RESULTS];
    int32_t yt_count;
    bool yt_searching;
    char yt_status[DJ_STR_SHORT];
    _Atomic uint64_t yt_search_gen;
    _Atomic uint64_t a_yt_res_gen;
    YtCacheSlot yt_cache[DJ_YT_CACHE_CAP];
    int32_t yt_cache_next;

    SpotifyEntry spotify_tracks[DJ_MAX_SPOTIFY];
    int32_t spotify_count;
    bool spotify_syncing;
    char spotify_status[DJ_STR_SHORT];
    char spotify_playlist[DJ_STR_SHORT];
    char spotify_url[DJ_STR_PATH];
    _Atomic uint64_t spotify_gen;

    MiEntry mi_results[DJ_MAX_MI_RESULTS];
    int32_t mi_count;
    bool mi_searching;
    char mi_status[DJ_STR_SHORT];

    char softtseek_dir[DJ_STR_PATH];
    char softtseek_root_dir[DJ_STR_PATH];
    char ss_extra_dirs[12][DJ_STR_PATH];
    int32_t ss_extra_count;
    _Atomic int32_t softtseek_status; /* 0=not found, 1=folder/DB synced, 2=LIVE running */
    _Atomic int32_t yt_ready;         /* 0=offline/missing yt-dlp, 1=ready */
    char cache_dir[DJ_STR_PATH];
    char yt_dlp_path[DJ_STR_PATH];
    char node_path[DJ_STR_PATH];
    char ffmpeg_path[DJ_STR_PATH];
    char curl_path[DJ_STR_PATH];

    /* OTA Beta Auto-Updater State */
    _Atomic int32_t ota_state; /* 0=idle, 1=checking, 2=available, 3=downloading, 4=restarting, 5=up_to_date, -1=error */
    char ota_latest_ver[32];
    char ota_download_url[DJ_STR_PATH];
    char ota_sha256[80];
    char ota_notes[DJ_STR_SHORT];
    char ota_status[DJ_STR_SHORT];
} EngineState;

static EngineState G;
static bool G_inited = false;

/* -------------------- Helpers -------------------- */
static void ensure_dir(const char *path) {
    char tmp[DJ_STR_PATH];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

static void str_copy(char *dst, size_t n, const char *src) {
    if (!dst || n == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    strncpy(dst, src, n - 1);
    dst[n - 1] = '\0';
}

static void shell_escape(const char *src, char *dst, size_t dst_sz) {
    size_t j = 0;
    if (j + 1 < dst_sz) dst[j++] = '\'';
    for (size_t i = 0; src && src[i] && j + 5 < dst_sz; i++) {
        if (src[i] == '\'') {
            dst[j++] = '\''; dst[j++] = '\\'; dst[j++] = '\''; dst[j++] = '\'';
        } else {
            dst[j++] = src[i];
        }
    }
    if (j + 2 < dst_sz) dst[j++] = '\'';
    dst[j] = '\0';
}

static bool has_audio_ext(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    char ext[16];
    size_t i = 0;
    for (dot++; *dot && i < sizeof(ext) - 1; dot++) ext[i++] = (char)tolower((unsigned char)*dot);
    ext[i] = '\0';
    return strcmp(ext, "mp3") == 0 || strcmp(ext, "wav") == 0 || strcmp(ext, "flac") == 0 ||
           strcmp(ext, "m4a") == 0 || strcmp(ext, "aiff") == 0 || strcmp(ext, "aif") == 0 ||
           strcmp(ext, "ogg") == 0 || strcmp(ext, "opus") == 0 || strcmp(ext, "aac") == 0;
}

static inline float peak_to_dbfs_norm(float peak) {
    if (peak <= 0.0001f) return 0.0f;
    float db = 20.0f * log10f(peak);
    float n = (db + 42.0f) / 42.0f;
    if (n < 0.0f) n = 0.0f;
    if (n > 1.0f) n = 1.0f;
    return n;
}

static inline void begin_deck_xfade(Deck *d, double new_pos) {
    if (!d->active || d->active->frames < 4) return;
    if (new_pos < 1.0) new_pos = 1.0;
    if (new_pos >= (double)(d->active->frames - 3)) new_pos = (double)(d->active->frames - 3);
    if (d->playing && fabs(new_pos - d->pos) > 24.0) {
        d->xfade_pos = d->pos;
        d->xfade_rem = 240;
        d->xfade_rate = fmax(0.25, fmin(2.0, 1.0 + (double)d->pitch + (double)d->nudge));
    }
    d->pos = new_pos;
    d->scrub_target = new_pos;
    d->kl_inited = false;
}

/* Sync wait-free atomic UI mirrors after audio/control state updates */
static inline void sync_deck_atomics(Deck *d) {
    atomic_store_explicit(&d->a_playing, d->playing, memory_order_relaxed);
    atomic_store_explicit(&d->a_loading, d->loading, memory_order_relaxed);
    atomic_store_explicit(&d->a_has_track, d->active != NULL, memory_order_relaxed);
    atomic_store_explicit(&d->a_snap, d->quantize_snap, memory_order_relaxed);
    atomic_store_explicit(&d->a_synced, d->synced, memory_order_relaxed);
    atomic_store_explicit(&d->a_key_lock, d->key_lock, memory_order_relaxed);
    atomic_store_explicit(&d->a_loop_active, d->loop_active, memory_order_relaxed);
    atomic_store_explicit(&d->a_loop_beats, d->loop_beats, memory_order_relaxed);
    atomic_store_f64(&d->a_pos_frames, d->pos);
    atomic_store_explicit(&d->a_pos_ns, clock_gettime_nsec_np(CLOCK_UPTIME_RAW), memory_order_relaxed);
    float play_rate = (d->playing && !d->scrub_active && d->active) ? (float)fmax(0.25, fmin(2.0, 1.0 + (double)d->pitch + (double)d->nudge)) : 0.0f;
    atomic_store_f32(&d->a_play_rate, play_rate);
    atomic_store_f64(&d->a_loop_start_frames, d->loop_start);
    atomic_store_f64(&d->a_loop_end_frames, d->loop_end);
    atomic_store_f32(&d->a_pitch, d->pitch);
    atomic_store_f32(&d->a_gain, d->gain);
    atomic_store_f32(&d->a_filter, d->filter_val);
    atomic_store_f32(&d->a_eq_low, d->eq_low);
    atomic_store_f32(&d->a_eq_mid, d->eq_mid);
    atomic_store_f32(&d->a_eq_high, d->eq_high);
    atomic_store_explicit(&d->a_kill_low, d->kill_low, memory_order_relaxed);
    atomic_store_explicit(&d->a_kill_mid, d->kill_mid, memory_order_relaxed);
    atomic_store_explicit(&d->a_kill_high, d->kill_high, memory_order_relaxed);
    atomic_store_f32(&d->a_vu_l, d->vu_l);
    atomic_store_f32(&d->a_vu_r, d->vu_r);
    for (int c = 0; c < DJ_MAX_CUES; c++) {
        atomic_store_f64(&d->a_hot_cues[c], d->hot_cues[c]);
    }
    if (d->active) {
        atomic_store_explicit(&d->a_wave_gen, d->active->generation, memory_order_relaxed);
        atomic_store_explicit(&d->a_dur_frames, d->active->frames, memory_order_relaxed);
        atomic_store_f32(&d->a_bpm, d->active->bpm);
        atomic_store_f32(&d->a_first_beat_sec, d->active->first_beat_sec);
        atomic_store_explicit(&d->a_cam_num, d->active->camelot_num, memory_order_relaxed);
        atomic_store_explicit(&d->a_cam_maj, d->active->camelot_maj, memory_order_relaxed);
    }
}

static inline void sync_sb_atomics(void) {
    uint32_t tot = G.preview_active_voices;
    for (int i = 0; i < DJ_MAX_PADS; i++) {
        atomic_store_explicit(&G.pads[i].a_loading, G.pads[i].loading, memory_order_relaxed);
        atomic_store_explicit(&G.pads[i].a_active_voices, G.pads[i].active_voices, memory_order_relaxed);
        atomic_store_f32(&G.pads[i].a_volume, G.pads[i].volume);
        tot += G.pads[i].active_voices;
    }
    atomic_store_explicit(&G.a_sb_total_voices, tot, memory_order_relaxed);
    atomic_store_explicit(&G.a_sb_poly, G.sb_polyphonic, memory_order_relaxed);
}

/* WSOLA normalized cross-correlation alignment (+/-384 samples = +/-8ms for bass/transient lock) */
static double wsola_align_pos(const float *pcm, uint64_t frames, double ref_pos, double target_pos, float *corr_out) {
    if (corr_out) *corr_out = 0.85f;
    if (frames < 1536) return target_pos;
    int64_t r0 = (int64_t)ref_pos;
    int64_t t0 = (int64_t)target_pos;
    if (r0 < 64 || r0 + 384 >= (int64_t)frames || t0 < 512 || t0 + 768 >= (int64_t)frames) return target_pos;
    double best_nc = -2.0;
    int best_off = 0;
    double aa = 0.0;
    for (int k = 0; k < 256; k += 4) {
        float a = pcm[(r0 + k) * 2] + pcm[(r0 + k) * 2 + 1];
        aa += (double)a * (double)a;
    }
    aa += 1e-9;
    for (int off = -384; off <= 384; off += 4) {
        double ab = 0.0, bb = 1e-9;
        for (int k = 0; k < 256; k += 4) {
            float a = pcm[(r0 + k) * 2] + pcm[(r0 + k) * 2 + 1];
            float b = pcm[(t0 + off + k) * 2] + pcm[(t0 + off + k) * 2 + 1];
            ab += (double)a * (double)b;
            bb += (double)b * (double)b;
        }
        double nc = ab / sqrt(aa * bb);
        if (nc > best_nc) { best_nc = nc; best_off = off; }
    }
    /* Single-sample local refinement around best coarse peak */
    int coarse = best_off;
    for (int off = coarse - 3; off <= coarse + 3; off++) {
        if (off < -384 || off > 384) continue;
        double ab = 0.0, bb = 1e-9;
        for (int k = 0; k < 256; k += 2) {
            float a = pcm[(r0 + k) * 2] + pcm[(r0 + k) * 2 + 1];
            float b = pcm[(t0 + off + k) * 2] + pcm[(t0 + off + k) * 2 + 1];
            ab += (double)a * (double)b;
            bb += (double)b * (double)b;
        }
        double nc = ab / sqrt(aa * bb);
        if (nc > best_nc) { best_nc = nc; best_off = off; }
    }
    if (corr_out) {
        float c = (float)best_nc;
        if (c < 0.0f) c = 0.0f;
        if (c > 1.0f) c = 1.0f;
        *corr_out = c;
    }
    double out = target_pos + (double)best_off;
    if (out < 1.0) out = 1.0;
    if (out >= (double)(frames - 4)) out = (double)(frames - 4);
    return out;
}

static void infer_metadata_from_path(const char *path, char *title, size_t tsz,
                                     char *artist, size_t asz, char *genre, size_t gsz,
                                     float *bpm_out, int32_t *cam_num, int32_t *cam_maj) {
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    char stem[DJ_STR_SHORT];
    str_copy(stem, sizeof(stem), base);
    char *dot = strrchr(stem, '.');
    if (dot) *dot = '\0';

    char *clean = stem;
    while (isdigit((unsigned char)*clean)) clean++;
    if (clean != stem && (*clean == '.' || *clean == ' ' || *clean == '-')) {
        while (*clean == '.' || *clean == ' ' || *clean == '-') clean++;
    } else {
        clean = stem;
    }

    char *dash = strstr(clean, " - ");
    if (dash) {
        size_t alen = (size_t)(dash - clean);
        if (alen >= asz) alen = asz - 1;
        memcpy(artist, clean, alen);
        artist[alen] = '\0';
        str_copy(title, tsz, dash + 3);
    } else {
        str_copy(title, tsz, clean);
        str_copy(artist, asz, "Local Artist");
    }

    *bpm_out = 0.0f;
    *cam_num = 0;
    *cam_maj = 0;
    char low[DJ_STR_PATH];
    size_t plen = strlen(path);
    size_t lmax = plen < sizeof(low) - 1 ? plen : sizeof(low) - 1;
    for (size_t i = 0; i < lmax; i++) low[i] = (char)tolower((unsigned char)path[i]);
    low[lmax] = '\0';

    char tokbuf[DJ_STR_SHORT];
    str_copy(tokbuf, sizeof(tokbuf), stem);
    char *savep = NULL;
    for (char *tok = strtok_r(tokbuf, " _-()[]", &savep); tok; tok = strtok_r(NULL, " _-()[]", &savep)) {
        size_t l = strlen(tok);
        if ((l == 2 || l == 3) && (tok[l - 1] == 'A' || tok[l - 1] == 'B' || tok[l - 1] == 'a' || tok[l - 1] == 'b')) {
            int n = atoi(tok);
            if (n >= 1 && n <= 12 && isdigit((unsigned char)tok[0])) {
                *cam_num = n;
                *cam_maj = (tok[l - 1] == 'B' || tok[l - 1] == 'b') ? 1 : 0;
            }
        } else if (l >= 2 && l <= 3 && isdigit((unsigned char)tok[0]) && isdigit((unsigned char)tok[1])) {
            bool all_d = true;
            for (size_t k = 0; k < l; k++) if (!isdigit((unsigned char)tok[k])) all_d = false;
            if (all_d) {
                int v = atoi(tok);
                if (v >= 68 && v <= 178 && *cam_num > 0) *bpm_out = (float)v;
            }
        }
    }

    if (strstr(low, "afrobeat") || strstr(low, "asake") || strstr(low, "wizkid") ||
        strstr(low, "ruger") || strstr(low, "blaqbonez") || strstr(low, "victony") ||
        strstr(low, "uganda") || strstr(low, "burna") || strstr(low, "rema")) {
        str_copy(genre, gsz, "Afrobeats");
    } else if (strstr(low, "drake") || strstr(low, "jay-z") || strstr(low, "jay‐z") ||
               strstr(low, "future") || strstr(low, "rap") || strstr(low, "hip")) {
        str_copy(genre, gsz, "Hip-Hop");
    } else if (strstr(low, "pinkpantheress") || strstr(low, "remix") || strstr(low, "dnb") ||
               strstr(low, "garage") || strstr(low, "uk")) {
        str_copy(genre, gsz, "UK Garage / DnB");
    } else if (strstr(low, "alicia") || strstr(low, "r&b") || strstr(low, "soul")) {
        str_copy(genre, gsz, "R&B");
    } else if (strstr(low, "house") || strstr(low, "techno") || strstr(low, "edm") || strstr(low, "club")) {
        str_copy(genre, gsz, "House / Club");
    } else {
        str_copy(genre, gsz, "Electronic / Pop");
    }

    uint32_t h = 2166136261u;
    for (size_t i = 0; base[i]; i++) { h ^= (uint8_t)base[i]; h *= 16777619u; }
    if (*bpm_out < 50.0f) {
        if (strcmp(genre, "Afrobeats") == 0) *bpm_out = 96.0f + (float)(h % 22);
        else if (strcmp(genre, "Hip-Hop") == 0) *bpm_out = 84.0f + (float)(h % 28);
        else if (strcmp(genre, "UK Garage / DnB") == 0) *bpm_out = 128.0f + (float)(h % 16);
        else if (strcmp(genre, "House / Club") == 0) *bpm_out = 120.0f + (float)(h % 12);
        else *bpm_out = 100.0f + (float)(h % 30);
    }
    if (*cam_num == 0) {
        *cam_num = (int32_t)((h % 12) + 1);
        *cam_maj = (int32_t)((h >> 8) & 1);
    }
}

/* -------------------- Serato-Grade Full-Rate 48kHz DSP Analysis -------------------- */
static int cmp_float_asc(const void *a, const void *b) {
    float fa = *(const float *)a;
    float fb = *(const float *)b;
    return (fa > fb) - (fa < fb);
}

static void analyze_track_dsp(AudioTrackBuf *tb) {
    if (!tb || !tb->pcm || tb->frames == 0) return;

    uint64_t frames = tb->frames;
    double frames_per_bin = (double)frames / (double)DJ_WAVE_BINS;
    if (frames_per_bin < 1.0) frames_per_bin = 1.0;

    /* Dedicated LP (190 Hz) + BP (850 Hz) + HP (2800 Hz): ZERO phase-subtraction bleed into mids! */
    Biquad lp_lo, bp_mid, hp_hi;
    memset(&lp_lo, 0, sizeof(lp_lo));
    memset(&bp_mid, 0, sizeof(bp_mid));
    memset(&hp_hi, 0, sizeof(hp_hi));
    biquad_lp(&lp_lo, 190.0f, 0.70710678f);
    biquad_bp(&bp_mid, 850.0f, 0.75f);
    biquad_hp(&hp_hi, 2800.0f, 0.70710678f);

    float *pk_arr = (float *)calloc(DJ_WAVE_BINS, sizeof(float));
    float *rms_arr = (float *)calloc(DJ_WAVE_BINS, sizeof(float));
    float *e_low = (float *)calloc(DJ_WAVE_BINS, sizeof(float));
    float *e_mid = (float *)calloc(DJ_WAVE_BINS, sizeof(float));
    float *e_high = (float *)calloc(DJ_WAVE_BINS, sizeof(float));
    if (!pk_arr || !rms_arr || !e_low || !e_mid || !e_high) {
        free(pk_arr); free(rms_arr); free(e_low); free(e_mid); free(e_high);
        return;
    }

    const float *pcm = tb->pcm;
    for (int b = 0; b < DJ_WAVE_BINS; b++) {
        uint64_t s0 = (uint64_t)((double)b * frames_per_bin);
        uint64_t s1 = (uint64_t)((double)(b + 1) * frames_per_bin);
        if (s1 > frames) s1 = frames;
        if (s1 <= s0) continue;

        float pk = 0.0f;
        double sum_sq = 0.0, sq_l = 0.0, sq_m = 0.0, sq_h = 0.0;
        for (uint64_t i = s0; i < s1; i++) {
            float m = 0.5f * (pcm[i * 2] + pcm[i * 2 + 1]);
            float am = fabsf(m);
            if (am > pk) pk = am;
            sum_sq += (double)(m * m);

            float lo = biquad_proc_mono(&lp_lo, m);
            float mi = biquad_proc_mono(&bp_mid, m);
            float hi = biquad_proc_mono(&hp_hi, m);
            sq_l += (double)(lo * lo);
            sq_m += (double)(mi * mi);
            sq_h += (double)(hi * hi);
        }
        double inv_n = 1.0 / (double)(s1 - s0);
        pk_arr[b] = pk;
        rms_arr[b] = (float)sqrt(sum_sq * inv_n);
        e_low[b] = (float)sqrt(sq_l * inv_n);
        e_mid[b] = (float)sqrt(sq_m * inv_n);
        e_high[b] = (float)sqrt(sq_h * inv_n);
    }

    /* 99.5th-percentile normalization preserves punchy dynamic contrast (NO brickwall sausage!) */
    float *sorted_pk = (float *)malloc(DJ_WAVE_BINS * sizeof(float));
    float norm_pk = 1.0f;
    if (sorted_pk) {
        memcpy(sorted_pk, pk_arr, DJ_WAVE_BINS * sizeof(float));
        qsort(sorted_pk, DJ_WAVE_BINS, sizeof(float), cmp_float_asc);
        norm_pk = sorted_pk[(int)(DJ_WAVE_BINS * 0.995f)];
        if (norm_pk < 0.05f) norm_pk = sorted_pk[DJ_WAVE_BINS - 1];
        if (norm_pk < 1e-4f) norm_pk = 1.0f;
        free(sorted_pk);
    }
    tb->norm_peak = norm_pk;

    /* 1b. Exact 64-frame peak/RMS mipmap (lossless envelope across 100% of samples -> zero shimmer) */
    uint64_t env_blocks = (frames + DJ_ENV_BLOCK - 1) / DJ_ENV_BLOCK;
    if (env_blocks > 0) {
        tb->env_pk64 = (float *)malloc((size_t)env_blocks * sizeof(float));
        tb->env_sq64 = (float *)malloc((size_t)env_blocks * sizeof(float));
        if (tb->env_pk64 && tb->env_sq64) {
            tb->env_blocks = env_blocks;
            for (uint64_t bi = 0; bi < env_blocks; bi++) {
                uint64_t f0 = bi * DJ_ENV_BLOCK;
                uint64_t f1 = f0 + DJ_ENV_BLOCK;
                if (f1 > frames) f1 = frames;
                float bpk = 0.0f, bsq = 0.0f;
                for (uint64_t f = f0; f < f1; f++) {
                    float m = 0.5f * (pcm[f * 2] + pcm[f * 2 + 1]);
                    float am = fabsf(m);
                    if (am > bpk) bpk = am;
                    bsq += m * m;
                }
                tb->env_pk64[bi] = bpk;
                tb->env_sq64[bi] = bsq;
            }
        } else {
            free(tb->env_pk64); tb->env_pk64 = NULL;
            free(tb->env_sq64); tb->env_sq64 = NULL;
            tb->env_blocks = 0;
        }
    }

    float max_l = 1e-4f, max_m = 1e-4f, max_h = 1e-4f;
    for (int b = 0; b < DJ_WAVE_BINS; b++) {
        if (e_low[b] > max_l) max_l = e_low[b];
        if (e_mid[b] > max_m) max_m = e_mid[b];
        if (e_high[b] > max_h) max_h = e_high[b];
    }
    float ref_band = fmaxf(max_l, fmaxf(max_m, max_h));
    float scale_l = 1.0f / fmaxf(0.16f * ref_band, max_l * 0.85f);
    float scale_m = 1.0f / fmaxf(0.14f * ref_band, max_m * 0.92f);
    float scale_h = 1.0f / fmaxf(0.08f * ref_band, max_h * 0.68f);

    for (int b = 0; b < DJ_WAVE_BINS; b++) {
        float np = pk_arr[b] / norm_pk;
        if (np > 1.0f) np = 1.0f;
        float shaped_pk = powf(np, 1.06f); /* Natural acoustic dynamic breathing */
        float nr = (rms_arr[b] / norm_pk);
        if (nr > shaped_pk * 0.72f) nr = shaped_pk * 0.72f;
        if (nr < 0.0f) nr = 0.0f;

        float nl = fminf(1.0f, e_low[b] * scale_l);
        float nm = fminf(1.0f, e_mid[b] * scale_m);
        float nh = fminf(1.0f, e_high[b] * scale_h);

        tb->wave_peak[b] = (uint8_t)(shaped_pk * 255.0f);
        tb->wave_rms[b] = (uint8_t)(nr * 255.0f);
        tb->wave_low[b] = (uint8_t)(nl * 255.0f);
        tb->wave_mid[b] = (uint8_t)(nm * 255.0f);
        tb->wave_high[b] = (uint8_t)(nh * 255.0f);
        tb->wave_trans[b] = 0;
    }

    /* 2. Sample-Accurate 5 ms Multi-Band Onset Transients + Dedicated Low-Band Kick Flux */
    const uint64_t t_hop = 240; /* 5.0 ms @ 48 kHz */
    uint64_t n_hops = frames / t_hop;
    tb->transient_count = 0;
    if (n_hops > 16) {
        float *h_flux = (float *)calloc(n_hops, sizeof(float));
        float *low_flux = (float *)calloc(n_hops, sizeof(float));
        if (h_flux && low_flux) {
            Biquad t_lp, t_bp, t_hp;
            memset(&t_lp, 0, sizeof(t_lp));
            memset(&t_bp, 0, sizeof(t_bp));
            memset(&t_hp, 0, sizeof(t_hp));
            biquad_lp(&t_lp, 190.0f, 0.7071f);
            biquad_bp(&t_bp, 900.0f, 0.75f);
            biquad_hp(&t_hp, 2800.0f, 0.7071f);

            float prev_l = 0.0f, prev_m = 0.0f, prev_h = 0.0f;
            float max_f = 1e-4f;
            for (uint64_t k = 0; k < n_hops; k++) {
                uint64_t base = k * t_hop;
                float sl = 0.0f, sm = 0.0f, sh = 0.0f;
                for (uint64_t j = 0; j < t_hop; j++) {
                    float x = 0.5f * (pcm[(base + j) * 2] + pcm[(base + j) * 2 + 1]);
                    float lo = biquad_proc_mono(&t_lp, x);
                    float mi = biquad_proc_mono(&t_bp, x);
                    float hi = biquad_proc_mono(&t_hp, x);
                    sl += lo * lo;
                    sm += mi * mi;
                    sh += hi * hi;
                }
                float rl = sqrtf(sl / (float)t_hop);
                float rm = sqrtf(sm / (float)t_hop);
                float rh = sqrtf(sh / (float)t_hop);
                float dl = rl - prev_l; if (dl < 0.0f) dl = 0.0f;
                float dm = rm - prev_m; if (dm < 0.0f) dm = 0.0f;
                float dh = rh - prev_h; if (dh < 0.0f) dh = 0.0f;
                float f = dl * 1.85f + dm * 1.30f + dh * 0.55f;
                h_flux[k] = f;
                low_flux[k] = dl;
                if (f > max_f) max_f = f;
                prev_l = rl; prev_m = rm; prev_h = rh;
            }

            /* Clean percussive NMS (75ms refractory = 15 hops) + onset backtrack + strength storage */
            int64_t last_peak_k = -100;
            for (uint64_t k = 2; k + 2 < n_hops; k++) {
                float f = h_flux[k];
                if (f <= max_f * 0.18f) continue;
                if (!(f > h_flux[k - 1] && f >= h_flux[k + 1] && f >= h_flux[k - 2] && f >= h_flux[k + 2])) continue;
                uint64_t w0 = k > 20 ? k - 20 : 0;
                uint64_t w1 = k + 20 < n_hops ? k + 20 : n_hops - 1;
                float sum = 0.0f;
                for (uint64_t j = w0; j <= w1; j++) sum += h_flux[j];
                float avg = sum / (float)(w1 - w0 + 1);
                if (f < avg * 2.25f) continue;

                if ((int64_t)k - last_peak_k < 15) {
                    if (tb->transient_count > 0 && f > h_flux[last_peak_k]) {
                        tb->transient_count--;
                    } else {
                        continue;
                    }
                }
                last_peak_k = (int64_t)k;

                uint64_t start_f = k * t_hop;
                uint64_t end_f = start_f + t_hop;
                if (end_f > frames) end_f = frames;
                float local_pk = 0.0f;
                for (uint64_t j = start_f; j < end_f; j++) {
                    float ax = fabsf(0.5f * (pcm[j * 2] + pcm[j * 2 + 1]));
                    if (ax > local_pk) local_pk = ax;
                }
                uint64_t exact_f = start_f;
                float thresh = local_pk * 0.18f;
                uint64_t bt0 = start_f > 120 ? start_f - 120 : 0;
                for (uint64_t j = bt0; j < end_f; j++) {
                    float ax = fabsf(0.5f * (pcm[j * 2] + pcm[j * 2 + 1]));
                    if (ax >= thresh) { exact_f = j; break; }
                }

                uint8_t str_u8 = (uint8_t)fminf(255.0f, (f / max_f) * 255.0f);
                if (tb->transient_count < DJ_MAX_TRANSIENTS) {
                    tb->transients[tb->transient_count] = exact_f;
                    tb->trans_strength[tb->transient_count] = str_u8;
                    tb->transient_count++;
                }
                int bin = (int)((double)exact_f / frames_per_bin);
                if (bin >= 0 && bin < DJ_WAVE_BINS) {
                    tb->wave_trans[bin] = (uint8_t)(0x80 | ((str_u8 >> 4) & 0x0F));
                }
            }

            /* 3. Unbiased BPM via Full 364-Lag Normalized Autocorrelation + Parabolic Interpolation */
            uint64_t w_start_k = n_hops > 2400 ? 1200 : 0;
            uint64_t w_len_k = n_hops - w_start_k;
            if (w_len_k > 10000) w_len_k = 10000;
            if (w_len_k > 800) {
                /* Compute lags 66..356 so EVERY BPM in [68..176] has full 2x harmonic comb! */
                float acf[364];
                memset(acf, 0, sizeof(acf));
                int max_lag = (w_len_k > 360) ? 356 : (int)(w_len_k - 4);
                for (int lag = 66; lag <= max_lag; lag++) {
                    double s = 0.0;
                    uint64_t cnt = w_len_k - (uint64_t)lag;
                    for (uint64_t k = 0; k < cnt; k++) {
                        s += (double)h_flux[w_start_k + k] * (double)h_flux[w_start_k + k + (uint64_t)lag];
                    }
                    acf[lag] = (float)(s / (double)cnt);
                }
                float best_score = -1.0f;
                int best_lag = 100;
                for (int lag = 68; lag <= 176; lag++) {
                    float comb = acf[lag];
                    if (lag * 2 <= max_lag) comb += 0.35f * acf[lag * 2];
                    if (lag / 2 >= 66) comb += 0.12f * acf[lag / 2];
                    float bpm_try = 12000.0f / (float)lag;
                    float prior = 1.0f + 0.14f * expf(-0.5f * powf((bpm_try - 108.0f) / 30.0f, 2.0f));
                    float sc = comb * prior;
                    if (sc > best_score) { best_score = sc; best_lag = lag; }
                }
                double y0 = (double)acf[best_lag - 1];
                double y1 = (double)acf[best_lag];
                double y2 = (double)acf[best_lag + 1];
                double denom = y0 - 2.0 * y1 + y2;
                double delta = fabs(denom) > 1e-12 ? 0.5 * (y0 - y2) / denom : 0.0;
                if (delta < -0.5) delta = -0.5;
                if (delta > 0.5) delta = 0.5;
                double exact_lag = (double)best_lag + delta;
                double detected = 12000.0 / exact_lag;
                if (detected >= 68.0 && detected <= 176.0 && best_score > 1e-6f) {
                    /* Keep 0.01 BPM internal precision to prevent grid drift across 5-min tracks */
                    tb->bpm = (float)(round(detected * 100.0) / 100.0);
                }

                /* 4-Beat Bar-1 Kick-Downbeat Phase Comb + Median Transient Attack Alignment! */
                double bpm_d = (double)(tb->bpm > 40.0f ? tb->bpm : 120.0f);
                double beat_hops = 12000.0 / bpm_d;
                int p_steps = (int)beat_hops;
                if (p_steps < 20) p_steps = 20;
                float best_ps = -1.0f;
                int best_ph = 0;
                for (int ph = 0; ph < p_steps; ph++) {
                    float ps = 0.0f;
                    for (double p = (double)ph; p < (double)w_len_k - 1.0; p += beat_hops) {
                        int idx = (int)llround(p);
                        if (idx >= 0 && (uint64_t)idx < w_len_k) ps += h_flux[w_start_k + (uint64_t)idx];
                    }
                    if (ps > best_ps) { best_ps = ps; best_ph = ph; }
                }
                double beat_sec = 60.0 / bpm_d;
                double anchor_sec = (double)(w_start_k + (uint64_t)best_ph) * 0.005;

                /* Score Bar-1 downbeat strictly using low-band KICK flux! */
                double best_bar_s = -1.0;
                int best_bar = 0;
                for (int b4 = 0; b4 < 4; b4++) {
                    double bs = 0.0;
                    for (double p = (double)best_ph + b4 * beat_hops; p < (double)w_len_k - 1.0; p += 4.0 * beat_hops) {
                        int idx = (int)llround(p);
                        if (idx >= 0 && (uint64_t)idx < w_len_k) bs += low_flux[w_start_k + (uint64_t)idx];
                    }
                    if (bs > best_bar_s) { best_bar_s = bs; best_bar = b4; }
                }
                double bar_anchor = anchor_sec + (double)best_bar * beat_sec;
                double bar_sec = 4.0 * beat_sec;
                double first_real_sec = tb->transient_count > 0
                    ? (double)tb->transients[0] / (double)DJ_SAMPLE_RATE : 0.0;

                /* Wrap strictly by bar_sec (preserving Bar-1 identity!) */
                double n_bars = floor((bar_anchor - first_real_sec) / bar_sec);
                double fb = bar_anchor - n_bars * bar_sec;
                while (fb < 0.0) fb += bar_sec;
                while (fb >= bar_sec && (fb - bar_sec) >= first_real_sec - 0.04) fb -= bar_sec;

                /* Fine median transient-snap refinement (±35ms) so gridlines slice exact attack pixels! */
                if (tb->transient_count > 8) {
                    float errs[128];
                    int n_err = 0;
                    double t_scan0 = (double)w_start_k * 0.005;
                    int64_t k0 = (int64_t)ceil((t_scan0 - fb) / beat_sec);
                    for (int64_t bi = k0; bi < k0 + 96 && n_err < 128; bi++) {
                        double gt = fb + (double)bi * beat_sec;
                        double gf = gt * (double)DJ_SAMPLE_RATE;
                        int lo = 0, hi = tb->transient_count - 1;
                        while (lo < hi) {
                            int m = (lo + hi) / 2;
                            if ((double)tb->transients[m] < gf) lo = m + 1; else hi = m;
                        }
                        double best_d = 0.035;
                        double best_s = 0.0;
                        bool found = false;
                        for (int j = lo - 1; j <= lo + 1; j++) {
                            if (j < 0 || j >= tb->transient_count) continue;
                            double dt = ((double)tb->transients[j] / (double)DJ_SAMPLE_RATE) - gt;
                            if (fabs(dt) < best_d) { best_d = fabs(dt); best_s = dt; found = true; }
                        }
                        if (found) errs[n_err++] = (float)best_s;
                    }
                    if (n_err >= 5) {
                        qsort(errs, (size_t)n_err, sizeof(float), cmp_float_asc);
                        fb += (double)errs[n_err / 2];
                        if (fb < 0.0) fb += bar_sec;
                    }
                }
                tb->first_beat_sec = (float)fb;
            }
        }
        free(h_flux);
        free(low_flux);
    }

    free(pk_arr); free(rms_arr); free(e_low); free(e_mid); free(e_high);

    /* 4. Chromagram + Krumhansl-Schmuckler Musical Key -> Camelot Wheel */
    if (frames > DJ_SAMPLE_RATE * 2) {
        double chroma[12] = {0};
        uint64_t kstart = frames / 3;
        uint64_t klen = DJ_SAMPLE_RATE * 12;
        if (kstart + klen > frames) { kstart = 0; klen = frames < DJ_SAMPLE_RATE * 12 ? frames : DJ_SAMPLE_RATE * 12; }
        uint64_t ds_len = klen / 4;
        if (ds_len > 24000) ds_len = 24000;
        const double sr_ds = (double)DJ_SAMPLE_RATE / 4.0;
        for (int pc = 0; pc < 12; pc++) {
            double total_p = 0.0;
            for (int oct = 0; oct < 3; oct++) {
                double midi = 48.0 + pc + oct * 12.0;
                double freq = 440.0 * pow(2.0, (midi - 69.0) / 12.0);
                double w = 2.0 * PI_D * freq / sr_ds;
                double coeff = 2.0 * cos(w);
                double s1 = 0.0, s2 = 0.0;
                for (uint64_t i = 0; i < ds_len; i++) {
                    uint64_t idx = (kstart + i * 4) * 2;
                    double x = 0.5 * ((double)pcm[idx] + (double)pcm[idx + 1]);
                    double s0 = x + coeff * s1 - s2;
                    s2 = s1; s1 = s0;
                }
                double p = s1 * s1 + s2 * s2 - coeff * s1 * s2;
                if (p > 0.0) total_p += sqrt(p);
            }
            chroma[pc] = total_p;
        }
        static const double maj_prof[12] = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
        static const double min_prof[12] = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17};
        static const int maj_to_cam[12] = {8, 3, 10, 5, 12, 7, 2, 9, 4, 11, 6, 1};
        static const int min_to_cam[12] = {5, 12, 7, 2, 9, 4, 11, 6, 1, 8, 3, 10};
        double best_c = -1e9;
        int best_num = 8, best_maj = 0;
        for (int root = 0; root < 12; root++) {
            double smaj = 0.0, smin = 0.0;
            for (int i = 0; i < 12; i++) {
                double cv = chroma[(root + i) % 12];
                smaj += cv * maj_prof[i];
                smin += cv * min_prof[i];
            }
            if (smaj > best_c) { best_c = smaj; best_num = maj_to_cam[root]; best_maj = 1; }
            if (smin > best_c) { best_c = smin; best_num = min_to_cam[root]; best_maj = 0; }
        }
        tb->camelot_num = best_num;
        tb->camelot_maj = best_maj;
    }
}

static double snap_to_nearest_transient(AudioTrackBuf *tb, double frame_pos) {
    if (!tb || tb->transient_count <= 0) return frame_pos;
    double max_dist = 0.060 * (double)DJ_SAMPLE_RATE;
    double best_dist = max_dist + 1.0;
    double best_f = frame_pos;
    int lo = 0, hi = tb->transient_count - 1;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if ((double)tb->transients[mid] < frame_pos) lo = mid + 1;
        else hi = mid;
    }
    for (int k = lo - 2; k <= lo + 2; k++) {
        if (k < 0 || k >= tb->transient_count) continue;
        double tf = (double)tb->transients[k];
        double d = fabs(tf - frame_pos);
        if (d < best_dist) { best_dist = d; best_f = tf; }
    }
    return best_f;
}

/* -------------------- Lock-Free 2x Retina Serato RGBA Waveform Rasterizers + Pixel Bar Numbers -------------------- */
static inline void serato_rgb_from_bands(float lo, float mi, float hi,
                                         uint8_t *r_out, uint8_t *g_out, uint8_t *b_out) {
    float sum = lo + mi + hi + 1e-5f;
    float wl = lo / sum;
    float wm = mi / sum;
    float wh = hi / sum;
    /* Crisp dominance separation (gamma = 1.95) for jewel-tone Serato crimson / emerald / cobalt */
    float pl = powf(wl, 1.95f);
    float pm = powf(wm, 1.95f);
    float ph = powf(wh, 1.95f);
    float psum = pl + pm + ph + 1e-5f;
    pl /= psum; pm /= psum; ph /= psum;

    float r = pl * 255.0f + pm * 18.0f  + ph * 20.0f;
    float g = pl * 20.0f  + pm * 238.0f + ph * 130.0f;
    float b = pl * 16.0f  + pm * 64.0f  + ph * 255.0f;
    float mx = fmaxf(r, fmaxf(g, b));
    if (mx > 1.0f) {
        float sc = 250.0f / mx;
        r *= sc; g *= sc; b *= sc;
    }
    *r_out = (uint8_t)fminf(255.0f, r);
    *g_out = (uint8_t)fminf(255.0f, g);
    *b_out = (uint8_t)fminf(255.0f, b);
}

static inline void blend_px(uint8_t *rgba, int w, int h, int x, int y,
                            uint8_t r, uint8_t g, uint8_t b, float a) {
    if (x < 0 || x >= w || y < 0 || y >= h || a <= 0.0f) return;
    if (a >= 0.999f) {
        size_t o = ((size_t)y * (size_t)w + (size_t)x) * 4;
        rgba[o] = r; rgba[o + 1] = g; rgba[o + 2] = b; rgba[o + 3] = 255;
        return;
    }
    size_t o = ((size_t)y * (size_t)w + (size_t)x) * 4;
    float ia = 1.0f - a;
    rgba[o]     = (uint8_t)(rgba[o] * ia + r * a);
    rgba[o + 1] = (uint8_t)(rgba[o + 1] * ia + g * a);
    rgba[o + 2] = (uint8_t)(rgba[o + 2] * ia + b * a);
    rgba[o + 3] = 255;
}

/* Crisp 3x5 bitmap digits scaled 2x for Retina Serato bar numbers (e.g. 1, 5, 17, 113)! */
static const uint8_t DIGITS_3X5[10][5] = {
    {7, 5, 5, 5, 7}, /* 0 */
    {2, 6, 2, 2, 7}, /* 1 */
    {7, 1, 7, 4, 7}, /* 2 */
    {7, 1, 7, 1, 7}, /* 3 */
    {5, 5, 7, 1, 1}, /* 4 */
    {7, 4, 7, 1, 7}, /* 5 */
    {7, 4, 7, 5, 7}, /* 6 */
    {7, 1, 2, 2, 2}, /* 7 */
    {7, 5, 7, 5, 7}, /* 8 */
    {7, 5, 7, 1, 7}, /* 9 */
};

static void draw_bar_number_pill(uint8_t *rgba, int w, int h, int x0, int y0, int bar_num) {
    char buf[16];
    int len = snprintf(buf, sizeof(buf), "%d", bar_num);
    if (len <= 0 || len > 5) return;
    int scale = (h >= 120) ? 2 : 1;
    int gw = 3 * scale;
    int gh = 5 * scale;
    int gap = scale;
    int pw = len * gw + (len - 1) * gap + 4 * scale;
    int ph = gh + 2 * scale;
    if (x0 + pw >= w - 2) return;
    /* Translucent obsidian pill backing */
    for (int py = y0; py < y0 + ph; py++) {
        for (int px = x0; px < x0 + pw; px++) {
            blend_px(rgba, w, h, px, py, 10, 12, 18, 0.82f);
        }
    }
    int cx = x0 + 2 * scale;
    int cy = y0 + scale;
    for (int ci = 0; ci < len; ci++) {
        int d = buf[ci] - '0';
        if (d < 0 || d > 9) continue;
        for (int r = 0; r < 5; r++) {
            uint8_t row = DIGITS_3X5[d][r];
            for (int c = 0; c < 3; c++) {
                if ((row >> (2 - c)) & 1) {
                    for (int sy = 0; sy < scale; sy++) {
                        for (int sx = 0; sx < scale; sx++) {
                            blend_px(rgba, w, h, cx + c * scale + sx, cy + r * scale + sy, 232, 236, 246, 0.96f);
                        }
                    }
                }
            }
        }
        cx += gw + gap;
    }
}

/* Full 8-Color Serato Hot Cue Palette */
static const uint8_t CUE_RGB[8][3] = {
    {232, 42, 48},   /* 1: Red */
    {248, 126, 26},  /* 2: Orange */
    {32, 146, 242},  /* 3: Electric Blue */
    {242, 206, 28},  /* 4: Yellow */
    {38, 206, 98},   /* 5: Emerald Green */
    {226, 48, 168},  /* 6: Magenta */
    {36, 202, 232},  /* 7: Cyan */
    {154, 86, 246},  /* 8: Purple */
};

static inline double deck_interp_pos_frames(const Deck *d, const AudioTrackBuf *tb) {
    double base = atomic_load_f64(&d->a_pos_frames);
    float rate = atomic_load_f32(&d->a_play_rate);
    if (rate > 0.001f && atomic_load_explicit(&d->a_playing, memory_order_relaxed)) {
        uint64_t t_prev = atomic_load_explicit(&d->a_pos_ns, memory_order_relaxed);
        uint64_t t_now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        if (t_prev > 0 && t_now > t_prev) {
            double dt = (double)(t_now - t_prev) * 1e-9;
            if (dt > 0.022) dt = 0.022;
            base += dt * (double)rate * (double)DJ_SAMPLE_RATE;
        }
    }
    if (tb && base > (double)(tb->frames - 1)) base = (double)(tb->frames - 1);
    if (base < 0.0) base = 0.0;
    return base;
}

/* LOCK-FREE 2x Retina PCM-Direct Serato Scrolling Waveform Rasterizer (ZERO audio_mu lock!) */
uint64_t dj_render_scroll_wave_rgba(int32_t deck, float zoom, uint8_t *rgba, size_t cap, int32_t w, int32_t h) {
    if (!rgba || w <= 0 || h <= 0 || cap < (size_t)w * (size_t)h * 4) return 0;

    size_t total_px = (size_t)w * (size_t)h;
    uint32_t *px32 = (uint32_t *)rgba;
    const uint32_t bg_px = 0xFF090605u; /* R=5, G=6, B=9, A=255 on little-endian */
    for (size_t i = 0; i < total_px; i++) px32[i] = bg_px;
    if (deck < 0 || deck > 1) return (uint64_t)(total_px * 4);

    /* Read retained ui_active under G.ui_mu ONLY -> NEVER contends with CoreAudio audio_mu! */
    AudioTrackBuf *tb = NULL;
    double pos = 0.0, pitch = 0.0, lp_s = 0.0, lp_e = 0.0;
    bool loop_on = false;
    double hot_cues_s[DJ_MAX_CUES];

    pthread_mutex_lock(&G.ui_mu);
    Deck *d = &G.decks[deck];
    tb = d->ui_active;
    if (tb && tb->frames >= 100) {
        track_buf_retain(tb);
    } else {
        tb = NULL;
    }
    pthread_mutex_unlock(&G.ui_mu);

    if (tb) {
        pos = deck_interp_pos_frames(d, tb) / (double)DJ_SAMPLE_RATE;
        pitch = (double)atomic_load_f32(&d->a_pitch);
        loop_on = atomic_load_explicit(&d->a_loop_active, memory_order_relaxed);
        lp_s = atomic_load_f64(&d->a_loop_start_frames) / (double)DJ_SAMPLE_RATE;
        lp_e = atomic_load_f64(&d->a_loop_end_frames) / (double)DJ_SAMPLE_RATE;
        for (int c = 0; c < DJ_MAX_CUES; c++) {
            double cf = atomic_load_f64(&d->a_hot_cues[c]);
            hot_cues_s[c] = cf >= 0.0 ? cf / (double)DJ_SAMPLE_RATE : -1.0;
        }
    }

    if (!tb) {
        int mid = h / 2;
        for (int x = 0; x < w; x++) blend_px(rgba, w, h, x, mid, 44, 48, 58, 1.0f);
        int cx = w / 2;
        for (int y = 0; y < h; y++) {
            blend_px(rgba, w, h, cx - 1, y, 232, 34, 42, 0.9f);
            blend_px(rgba, w, h, cx, y, 255, 255, 255, 1.0f);
            blend_px(rgba, w, h, cx + 1, y, 232, 34, 42, 0.9f);
        }
        return (uint64_t)(total_px * 4);
    }

    double dur = (double)tb->frames / (double)DJ_SAMPLE_RATE;
    double bpm = tb->bpm > 40.0f ? (double)tb->bpm : 120.0;
    double first_beat = (double)tb->first_beat_sec;
    float inv_norm = (tb->norm_peak > 1e-4f) ? (1.0f / tb->norm_peak) : 1.0f;

    double z = zoom < 0.5f ? 0.5 : (zoom > 8.0f ? 8.0 : (double)zoom);
    double window_sec = (12.0 / z) * (1.0 + pitch);
    if (window_sec < 0.8) window_sec = 0.8;
    double t_left = pos - window_sec * 0.5;
    double sec_per_px = window_sec / (double)w;

    /* 1. Active loop blue wash (underneath waveform) */
    if (loop_on && lp_e > lp_s) {
        int lx0 = (int)floor((lp_s - t_left) / sec_per_px);
        int lx1 = (int)ceil((lp_e - t_left) / sec_per_px);
        if (lx0 < 0) lx0 = 0; if (lx1 > w) lx1 = w;
        for (int y = 0; y < h; y++) {
            for (int x = lx0; x < lx1; x++) blend_px(rgba, w, h, x, y, 24, 132, 232, 0.22f);
        }
    }

    /* 2. PCM-Direct Sample-Accurate Serato RGB Waveform (ZERO 30ms ramps, ZERO salmon chalk!) */
    float mid_y = (float)h * 0.5f;
    float max_half = (float)h * 0.43f;
    double bins_per_sec = (double)(DJ_WAVE_BINS - 1) / dur;
    const float *pcm = tb->pcm;
    uint64_t total_frames = tb->frames;

    for (int x = 0; x < w; x++) {
        double t0 = t_left + (double)x * sec_per_px;
        double t1 = t0 + sec_per_px;
        if (t1 < 0.0 || t0 > dur) continue;
        if (t0 < 0.0) t0 = 0.0;
        if (t1 > dur) t1 = dur;

        /* Lossless mipmap + boundary PCM envelope (100% sample coverage -> zero frame shimmer!) */
        uint64_t f0 = (uint64_t)(t0 * (double)DJ_SAMPLE_RATE);
        uint64_t f1 = (uint64_t)(t1 * (double)DJ_SAMPLE_RATE);
        if (f1 <= f0) f1 = f0 + 1;
        if (f1 > total_frames) f1 = total_frames;
        float pk_raw = 0.0f;
        float sq_sum = 0.0f;
        uint64_t n_s = f1 - f0;

        if (tb->env_pk64 && tb->env_sq64 && n_s > DJ_ENV_BLOCK * 2) {
            uint64_t b_first = (f0 + DJ_ENV_BLOCK - 1) / DJ_ENV_BLOCK;
            uint64_t b_last = f1 / DJ_ENV_BLOCK;
            if (b_last > tb->env_blocks) b_last = tb->env_blocks;
            uint64_t head_end = b_first * DJ_ENV_BLOCK;
            if (head_end > f1) head_end = f1;
            for (uint64_t f = f0; f < head_end; f++) {
                float m = 0.5f * (pcm[f * 2] + pcm[f * 2 + 1]);
                float am = fabsf(m);
                if (am > pk_raw) pk_raw = am;
                sq_sum += m * m;
            }
            for (uint64_t bi = b_first; bi < b_last; bi++) {
                float bpk = tb->env_pk64[bi];
                if (bpk > pk_raw) pk_raw = bpk;
                sq_sum += tb->env_sq64[bi];
            }
            uint64_t tail_start = b_last * DJ_ENV_BLOCK;
            if (tail_start < head_end) tail_start = head_end;
            for (uint64_t f = tail_start; f < f1; f++) {
                float m = 0.5f * (pcm[f * 2] + pcm[f * 2 + 1]);
                float am = fabsf(m);
                if (am > pk_raw) pk_raw = am;
                sq_sum += m * m;
            }
        } else {
            for (uint64_t f = f0; f < f1; f++) {
                float m = 0.5f * (pcm[f * 2] + pcm[f * 2 + 1]);
                float am = fabsf(m);
                if (am > pk_raw) pk_raw = am;
                sq_sum += m * m;
            }
        }
        float pk = fminf(1.0f, pk_raw * inv_norm);
        float rms = n_s > 0 ? fminf(pk * 0.65f, sqrtf(sq_sum / (float)n_s) * inv_norm * 1.15f) : 0.0f;

        /* Smooth spectral RGB hue from 8192-bin bandpass analysis */
        double fb_mid = (0.5 * (t0 + t1)) * bins_per_sec;
        int b0 = (int)floor(fb_mid);
        if (b0 < 0) b0 = 0; if (b0 >= DJ_WAVE_BINS) b0 = DJ_WAVE_BINS - 1;
        int bn = b0 + 1 < DJ_WAVE_BINS ? b0 + 1 : b0;
        float fr = (float)(fb_mid - (double)b0);
        if (fr < 0.0f) fr = 0.0f; if (fr > 1.0f) fr = 1.0f;
        float ifr = 1.0f - fr;
        float lo = (tb->wave_low[b0] * ifr + tb->wave_low[bn] * fr) / 255.0f;
        float mi = (tb->wave_mid[b0] * ifr + tb->wave_mid[bn] * fr) / 255.0f;
        float hi = (tb->wave_high[b0] * ifr + tb->wave_high[bn] * fr) / 255.0f;

        uint8_t cr, cg, cb;
        serato_rgb_from_bands(lo, mi, hi, &cr, &cg, &cb);

        float half_h = pk * max_half;
        if (half_h < 1.0f) half_h = 1.0f;
        float core_h = fminf(half_h * 0.65f, rms * max_half);
        float outer_span = fmaxf(1.5f, half_h - core_h);

        int y_top = (int)floorf(mid_y - half_h);
        int y_bot = (int)ceilf(mid_y + half_h);
        if (y_top < 2) y_top = 2;
        if (y_bot > h - 3) y_bot = h - 3;

        for (int y = y_top; y <= y_bot; y++) {
            float dy = fabsf((float)y + 0.5f - mid_y);
            if (dy > half_h + 0.5f) continue;
            float cov = (dy > half_h - 0.5f) ? fmaxf(0.0f, half_h + 0.5f - dy) : 1.0f;
            float shade;
            if (dy <= core_h) {
                /* 100% pure saturated chroma at full luminance (ZERO white chalk!) */
                shade = 1.0f;
            } else {
                /* Smooth 3D Serato outer silhouette gradient (94% down to 56%, zero harsh step!) */
                float t = (dy - core_h) / outer_span;
                if (t > 1.0f) t = 1.0f;
                shade = 0.94f - 0.38f * t;
            }
            uint8_t pr = (uint8_t)((float)cr * shade);
            uint8_t pg = (uint8_t)((float)cg * shade);
            uint8_t pb = (uint8_t)((float)cb * shade);
            blend_px(rgba, w, h, x, y, pr, pg, pb, cov);
        }
    }

    /* 3. Beat Grid Composited OVER Waveform + Serato Red Bar-1 Caps + Pixel Bar Numbers! */
    double beat_sec = 60.0 / bpm;
    int64_t b_start = (int64_t)floor((fmax(0.0, t_left) - first_beat) / beat_sec) - 1;
    int64_t b_end = (int64_t)ceil((fmin(dur, t_left + window_sec) - first_beat) / beat_sec) + 1;
    int cap_h = (h >= 120) ? 14 : 8;
    for (int64_t bi = b_start; bi <= b_end; bi++) {
        double bt = first_beat + (double)bi * beat_sec;
        if (bt < 0.0 || bt > dur) continue;
        int bx = (int)llround((bt - t_left) / sec_per_px);
        if (bx < 0 || bx >= w) continue;
        int64_t mod4 = ((bi % 4) + 4) % 4;
        bool is_bar = (mod4 == 0);
        if (is_bar) {
            for (int y = 0; y < h; y++) {
                blend_px(rgba, w, h, bx, y, 240, 244, 255, 0.44f);
            }
            /* Bold crimson Bar-1 top & bottom caps */
            for (int y = 0; y < cap_h && y < h; y++) {
                blend_px(rgba, w, h, bx - 1, y, 238, 46, 54, 0.95f);
                blend_px(rgba, w, h, bx,     y, 255, 84, 90, 1.0f);
                blend_px(rgba, w, h, bx + 1, y, 238, 46, 54, 0.95f);
            }
            for (int y = h - cap_h; y < h; y++) {
                if (y >= 0) {
                    blend_px(rgba, w, h, bx - 1, y, 238, 46, 54, 0.90f);
                    blend_px(rgba, w, h, bx,     y, 255, 84, 90, 1.0f);
                    blend_px(rgba, w, h, bx + 1, y, 238, 46, 54, 0.90f);
                }
            }
            /* Crisp Serato Bar Number (1, 2, 3...) */
            if (bi >= 0) {
                int bar_num = (int)(bi / 4) + 1;
                draw_bar_number_pill(rgba, w, h, bx + 4, 3, bar_num);
            }
        } else {
            for (int y = 0; y < h; y++) {
                blend_px(rgba, w, h, bx, y, 185, 195, 215, 0.22f);
            }
            for (int y = 0; y < 5 && y < h; y++) blend_px(rgba, w, h, bx, y, 210, 218, 232, 0.65f);
            for (int y = h - 5; y < h; y++) if (y >= 0) blend_px(rgba, w, h, bx, y, 210, 218, 232, 0.65f);
        }
    }

    /* 4. Clean Bottom-Edge Transient Micro-Chevrons (14px de-clutter, ZERO top-edge T-clutter!) */
    if (tb->transient_count > 0) {
        double f_left = t_left * (double)DJ_SAMPLE_RATE;
        double f_right = (t_left + window_sec) * (double)DJ_SAMPLE_RATE;
        int lo_i = 0, hi_i = tb->transient_count - 1;
        while (lo_i < hi_i) {
            int mid = (lo_i + hi_i) / 2;
            if ((double)tb->transients[mid] < f_left) lo_i = mid + 1;
            else hi_i = mid;
        }
        int min_gap = (w >= 1200) ? 20 : 12;
        double min_frames_gap = (double)min_gap * sec_per_px * (double)DJ_SAMPLE_RATE;
        double last_drawn_tf = -1e12;
        int th = (h >= 120) ? 8 : 5;
        for (int k = 0; k < tb->transient_count; k++) {
            double tf = (double)tb->transients[k];
            if (tf - last_drawn_tf < min_frames_gap) continue;
            last_drawn_tf = tf;
            if (tf < f_left) continue;
            if (tf > f_right) break;
            int tx = (int)llround(((tf / (double)DJ_SAMPLE_RATE) - t_left) / sec_per_px);
            if (tx < 2 || tx >= w - 2) continue;
            float sa = 0.55f + 0.40f * ((float)tb->trans_strength[k] / 255.0f);
            /* Upward micro-triangle at bottom margin (never collides with top bar numbers!) */
            for (int dy = 0; dy < th; dy++) {
                int span_x = dy / 2;
                int py = h - 2 - (th - 1 - dy);
                for (int dx = -span_x; dx <= span_x; dx++) {
                    blend_px(rgba, w, h, tx + dx, py, 248, 184, 48, sa);
                }
            }
        }
    }

    /* 5. Loop top/bottom solid Serato electric-blue rails */
    if (loop_on && lp_e > lp_s) {
        int lx0 = (int)floor((lp_s - t_left) / sec_per_px);
        int lx1 = (int)ceil((lp_e - t_left) / sec_per_px);
        if (lx0 < 0) lx0 = 0; if (lx1 > w) lx1 = w;
        int rh = (h >= 120) ? 4 : 3;
        for (int x = lx0; x < lx1; x++) {
            for (int y = 0; y < rh && y < h; y++) blend_px(rgba, w, h, x, y, 36, 162, 255, 1.0f);
            for (int y = h - rh; y < h; y++) if (y >= 0) blend_px(rgba, w, h, x, y, 36, 162, 255, 1.0f);
        }
    }

    /* 6. All 8 Hot Cue Vertical Stems + Outlined Flag Triangles */
    int flag_sz = (h >= 120) ? 14 : 9;
    for (int c = 0; c < DJ_MAX_CUES; c++) {
        if (hot_cues_s[c] < 0.0) continue;
        int cx = (int)llround((hot_cues_s[c] - t_left) / sec_per_px);
        if (cx < 0 || cx >= w) continue;
        uint8_t cr = CUE_RGB[c][0], cg = CUE_RGB[c][1], cb = CUE_RGB[c][2];
        for (int y = 0; y < h; y++) {
            blend_px(rgba, w, h, cx - 1, y, 0, 0, 0, 0.78f);
            blend_px(rgba, w, h, cx,     y, cr, cg, cb, 0.96f);
            blend_px(rgba, w, h, cx + 1, y, cr, cg, cb, 0.90f);
            blend_px(rgba, w, h, cx + 2, y, 0, 0, 0, 0.78f);
        }
        for (int dy = 0; dy < flag_sz; dy++) {
            int span = flag_sz - dy;
            for (int dx = 0; dx < span; dx++) {
                blend_px(rgba, w, h, cx + dx, dy, cr, cg, cb, 1.0f);
            }
        }
    }

    track_buf_release(tb);

    /* 7. Razor-Sharp Retina Center Playhead */
    int pcx = w / 2;
    for (int y = 0; y < h; y++) {
        blend_px(rgba, w, h, pcx - 3, y, 0, 0, 0, 0.72f);
        blend_px(rgba, w, h, pcx - 2, y, 236, 36, 44, 0.94f);
        blend_px(rgba, w, h, pcx - 1, y, 255, 255, 255, 0.98f);
        blend_px(rgba, w, h, pcx,     y, 255, 255, 255, 0.98f);
        blend_px(rgba, w, h, pcx + 1, y, 236, 36, 44, 0.94f);
        blend_px(rgba, w, h, pcx + 2, y, 0, 0, 0, 0.72f);
    }

    return (uint64_t)(total_px * 4);
}

/* LOCK-FREE 2x Retina Serato Overview Waveform (ZERO audio_mu lock!) */
uint64_t dj_render_overview_wave_rgba(int32_t deck, float zoom, uint8_t *rgba, size_t cap, int32_t w, int32_t h) {
    if (!rgba || w <= 0 || h <= 0 || cap < (size_t)w * (size_t)h * 4) return 0;

    size_t total_px = (size_t)w * (size_t)h;
    uint32_t *px32 = (uint32_t *)rgba;
    const uint32_t ov_bg = 0xFF0D0908u; /* R=8, G=9, B=13, A=255 */
    for (size_t i = 0; i < total_px; i++) px32[i] = ov_bg;
    if (deck < 0 || deck > 1) return (uint64_t)(total_px * 4);

    AudioTrackBuf *tb = NULL;
    double pos = 0.0, pitch = 0.0, lp_s = 0.0, lp_e = 0.0;
    bool loop_on = false;
    double hot_cues_f[DJ_MAX_CUES];

    pthread_mutex_lock(&G.ui_mu);
    Deck *d = &G.decks[deck];
    tb = d->ui_active;
    if (tb && tb->frames >= 100) {
        track_buf_retain(tb);
    } else {
        tb = NULL;
    }
    pthread_mutex_unlock(&G.ui_mu);

    if (tb) {
        pos = atomic_load_f64(&d->a_pos_frames) / (double)DJ_SAMPLE_RATE;
        pitch = (double)atomic_load_f32(&d->a_pitch);
        loop_on = atomic_load_explicit(&d->a_loop_active, memory_order_relaxed);
        lp_s = atomic_load_f64(&d->a_loop_start_frames);
        lp_e = atomic_load_f64(&d->a_loop_end_frames);
        for (int c = 0; c < DJ_MAX_CUES; c++) {
            hot_cues_f[c] = atomic_load_f64(&d->a_hot_cues[c]);
        }
    }

    if (!tb) {
        int mid = h / 2;
        for (int x = 0; x < w; x++) blend_px(rgba, w, h, x, mid, 38, 42, 52, 1.0f);
        return (uint64_t)(total_px * 4);
    }

    double dur = (double)tb->frames / (double)DJ_SAMPLE_RATE;
    double norm_pos = dur > 0.05 ? pos / dur : 0.0;
    if (norm_pos < 0.0) norm_pos = 0.0; if (norm_pos > 1.0) norm_pos = 1.0;
    int play_x = (int)llround(norm_pos * (double)(w - 1));
    if (play_x < 3) play_x = 3; if (play_x > w - 4) play_x = w - 4;

    float mid_y = (float)h * 0.5f;
    float max_half = (float)h * 0.43f;

    for (int x = 0; x < w; x++) {
        int b0 = (int)(((double)x / (double)w) * (double)DJ_WAVE_BINS);
        int b1 = (int)(((double)(x + 1) / (double)w) * (double)DJ_WAVE_BINS) - 1;
        if (b0 < 0) b0 = 0; if (b1 < b0) b1 = b0; if (b1 >= DJ_WAVE_BINS) b1 = DJ_WAVE_BINS - 1;

        float pk = 0.0f, rms_sum = 0.0f, lo = 0.0f, mi = 0.0f, hi = 0.0f, w_sum = 0.0f;
        int n_b = 0;
        for (int b = b0; b <= b1; b++) {
            float bp = (float)tb->wave_peak[b] / 255.0f;
            float br = (float)tb->wave_rms[b] / 255.0f;
            if (bp > pk) pk = bp;
            rms_sum += br;
            n_b++;
            float wt = bp + 0.05f;
            lo += ((float)tb->wave_low[b] / 255.0f) * wt;
            mi += ((float)tb->wave_mid[b] / 255.0f) * wt;
            hi += ((float)tb->wave_high[b] / 255.0f) * wt;
            w_sum += wt;
        }
        float rms_avg = n_b > 0 ? rms_sum / (float)n_b : 0.0f;
        if (w_sum > 0.0f) { lo /= w_sum; mi /= w_sum; hi /= w_sum; }

        uint8_t cr, cg, cb;
        serato_rgb_from_bands(lo, mi, hi, &cr, &cg, &cb);
        float played_dim = (x < play_x) ? 0.54f : 1.0f;

        /* Anti-brickwall dynamic height + 2-tone Serato RMS core depth! */
        float env_h = (0.76f * pk + 0.24f * rms_avg) * max_half;
        if (env_h < 1.2f) env_h = 1.2f;
        float core_h = fminf(env_h * 0.68f, rms_avg * max_half * 1.05f);

        int y_top = (int)floorf(mid_y - env_h);
        int y_bot = (int)ceilf(mid_y + env_h);
        if (y_top < 2) y_top = 2; if (y_bot > h - 3) y_bot = h - 3;

        for (int y = y_top; y <= y_bot; y++) {
            float dy = fabsf((float)y + 0.5f - mid_y);
            if (dy > env_h + 0.5f) continue;
            float cov = (dy > env_h - 0.5f) ? fmaxf(0.0f, env_h + 0.5f - dy) : 1.0f;
            float shade = 1.0f;
            if (dy > core_h) {
                float denom = env_h - core_h;
                float t = (denom > 0.5f) ? ((dy - core_h) / denom) : 1.0f;
                if (t > 1.0f) t = 1.0f;
                shade = 0.94f - 0.36f * t;
            }
            float mul = shade * played_dim;
            blend_px(rgba, w, h, x, y,
                     (uint8_t)((float)cr * mul), (uint8_t)((float)cg * mul), (uint8_t)((float)cb * mul), cov);
        }
    }

    /* Subtle 1-minute time scale ticks along bottom */
    for (double m = 60.0; m < dur; m += 60.0) {
        int mx = (int)llround((m / dur) * (double)(w - 1));
        for (int y = h - 6; y < h - 1; y++) {
            blend_px(rgba, w, h, mx, y, 220, 228, 244, 0.42f);
        }
    }

    /* Loop region highlight */
    if (loop_on && lp_e > lp_s && dur > 0.1) {
        int lx0 = (int)((lp_s / (double)tb->frames) * (double)w);
        int lx1 = (int)((lp_e / (double)tb->frames) * (double)w);
        if (lx0 < 0) lx0 = 0; if (lx1 > w) lx1 = w;
        for (int x = lx0; x < lx1; x++) {
            for (int y = 0; y < 3; y++) blend_px(rgba, w, h, x, y, 36, 162, 255, 1.0f);
            for (int y = h - 3; y < h; y++) blend_px(rgba, w, h, x, y, 36, 162, 255, 1.0f);
        }
    }

    /* High-contrast zoom viewport bracket with subtle translucent wash */
    double z = zoom < 0.5f ? 0.5 : (double)zoom;
    double win_sec = (12.0 / z) * (1.0 + pitch);
    int half_vw = (int)llround(((win_sec * 0.5) / dur) * (double)w);
    if (half_vw < 10) half_vw = 10;
    int vx0 = play_x - half_vw; if (vx0 < 1) vx0 = 1;
    int vx1 = play_x + half_vw; if (vx1 >= w - 1) vx1 = w - 2;
    for (int x = vx0; x <= vx1; x++) {
        blend_px(rgba, w, h, x, 1, 240, 246, 255, 0.78f);
        blend_px(rgba, w, h, x, h - 2, 240, 246, 255, 0.78f);
    }
    for (int y = 1; y < h - 1; y++) {
        blend_px(rgba, w, h, vx0 - 1, y, 0, 0, 0, 0.70f);
        blend_px(rgba, w, h, vx0,     y, 240, 246, 255, 0.72f);
        blend_px(rgba, w, h, vx1,     y, 240, 246, 255, 0.72f);
        blend_px(rgba, w, h, vx1 + 1, y, 0, 0, 0, 0.70f);
    }

    /* All 8 Hot Cues: clamped to [2, w-3] (fixes cue-at-0:00!) + dark contrast outline! */
    int tri_h = (h >= 50) ? 10 : 6;
    for (int c = 0; c < DJ_MAX_CUES; c++) {
        if (hot_cues_f[c] < 0.0) continue;
        int cx = (int)llround((hot_cues_f[c] / (double)tb->frames) * (double)(w - 1));
        if (cx < 2) cx = 2; if (cx > w - 3) cx = w - 3;
        uint8_t cr = CUE_RGB[c][0], cg = CUE_RGB[c][1], cb = CUE_RGB[c][2];
        for (int y = 0; y < h; y++) {
            blend_px(rgba, w, h, cx - 1, y, 0, 0, 0, 0.85f);
            blend_px(rgba, w, h, cx,     y, cr, cg, cb, 0.96f);
            blend_px(rgba, w, h, cx + 1, y, 0, 0, 0, 0.85f);
        }
        for (int dy = 0; dy < tri_h; dy++) {
            int span = dy;
            int py = h - 1 - (tri_h - 1 - dy);
            blend_px(rgba, w, h, cx - span - 1, py, 0, 0, 0, 0.85f);
            blend_px(rgba, w, h, cx + span + 1, py, 0, 0, 0, 0.85f);
            for (int dx = -span; dx <= span; dx++) {
                blend_px(rgba, w, h, cx + dx, py, cr, cg, cb, 1.0f);
            }
        }
    }

    track_buf_release(tb);

    /* High-contrast Playhead Needle + 6px Downward Top Pointer Cap! */
    for (int y = 0; y < h; y++) {
        blend_px(rgba, w, h, play_x - 2, y, 0, 0, 0, 0.88f);
        blend_px(rgba, w, h, play_x - 1, y, 238, 36, 44, 1.0f);
        blend_px(rgba, w, h, play_x,     y, 255, 255, 255, 1.0f);
        blend_px(rgba, w, h, play_x + 1, y, 238, 36, 44, 1.0f);
        blend_px(rgba, w, h, play_x + 2, y, 0, 0, 0, 0.88f);
    }
    int cap_sz = (h >= 50) ? 7 : 4;
    for (int dy = 0; dy < cap_sz; dy++) {
        int span = cap_sz - dy;
        for (int dx = -span; dx <= span; dx++) {
            blend_px(rgba, w, h, play_x + dx, dy, 255, 255, 255, 0.96f);
        }
    }
    return (uint64_t)(total_px * 4);
}

/* -------------------- Native CoreAudio ExtAudioFile + ffmpeg Fallback Decoder -------------------- */
static float *decode_file_coreaudio(const char *path, uint64_t *out_frames) {
    *out_frames = 0;
    if (!path || !path[0]) return NULL;
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault, (const UInt8 *)path, (CFIndex)strlen(path), false);
    if (!url) return NULL;
    ExtAudioFileRef ext = NULL;
    OSStatus err = ExtAudioFileOpenURL(url, &ext);
    CFRelease(url);
    if (err != noErr || !ext) return NULL;

    AudioStreamBasicDescription fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.mSampleRate = (Float64)DJ_SAMPLE_RATE;
    fmt.mFormatID = kAudioFormatLinearPCM;
    fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    fmt.mBytesPerPacket = 8;
    fmt.mFramesPerPacket = 1;
    fmt.mBytesPerFrame = 8;
    fmt.mChannelsPerFrame = 2;
    fmt.mBitsPerChannel = 32;
    if (ExtAudioFileSetProperty(ext, kExtAudioFileProperty_ClientDataFormat, sizeof(fmt), &fmt) != noErr) {
        ExtAudioFileDispose(ext);
        return NULL;
    }

    size_t cap_floats = DJ_SAMPLE_RATE * 2 * 16;
    size_t len_floats = 0;
    float *buf = (float *)malloc(cap_floats * sizeof(float));
    if (!buf) { ExtAudioFileDispose(ext); return NULL; }

    const UInt32 chunk_frames = 16384;
    float *chunk = (float *)malloc((size_t)chunk_frames * 2 * sizeof(float));
    if (!chunk) { free(buf); ExtAudioFileDispose(ext); return NULL; }

    const size_t max_floats = (size_t)DJ_SAMPLE_RATE * 2 * 900;
    while (len_floats < max_floats) {
        UInt32 n_frames = chunk_frames;
        AudioBufferList abl;
        abl.mNumberBuffers = 1;
        abl.mBuffers[0].mNumberChannels = 2;
        abl.mBuffers[0].mDataByteSize = chunk_frames * 8;
        abl.mBuffers[0].mData = chunk;
        err = ExtAudioFileRead(ext, &n_frames, &abl);
        if (err != noErr || n_frames == 0) break;
        size_t n = (size_t)n_frames * 2;
        if (len_floats + n > max_floats) n = max_floats - len_floats;
        if (len_floats + n > cap_floats) {
            cap_floats *= 2;
            if (cap_floats < len_floats + n) cap_floats = len_floats + n;
            float *nb = (float *)realloc(buf, cap_floats * sizeof(float));
            if (!nb) { free(chunk); free(buf); ExtAudioFileDispose(ext); return NULL; }
            buf = nb;
        }
        memcpy(buf + len_floats, chunk, n * sizeof(float));
        len_floats += n;
    }
    free(chunk);
    ExtAudioFileDispose(ext);
    if (len_floats < 2) { free(buf); return NULL; }
    *out_frames = len_floats / 2;
    return buf;
}

static float *decode_file_ffmpeg(const char *path, uint64_t *out_frames) {
    float *ca_pcm = decode_file_coreaudio(path, out_frames);
    if (ca_pcm && *out_frames >= 100) return ca_pcm;
    free(ca_pcm);
    *out_frames = 0;
    if (!G.ffmpeg_path[0] || access(G.ffmpeg_path, X_OK) != 0) return NULL;

    char esc[DJ_STR_PATH * 2];
    shell_escape(path, esc, sizeof(esc));
    char cmd[DJ_STR_PATH * 3];
    snprintf(cmd, sizeof(cmd), "%s -v error -i %s -f f32le -ac 2 -ar %d pipe:1",
             G.ffmpeg_path, esc, DJ_SAMPLE_RATE);
    FILE *fp = popen(cmd, "r");
    if (!fp) return NULL;

    size_t cap_floats = DJ_SAMPLE_RATE * 2 * 16;
    size_t len_floats = 0;
    float *buf = (float *)malloc(cap_floats * sizeof(float));
    if (!buf) { pclose(fp); return NULL; }

    float chunk[8192];
    size_t n;
    const size_t max_floats = (size_t)DJ_SAMPLE_RATE * 2 * 900;
    while ((n = fread(chunk, sizeof(float), 8192, fp)) > 0) {
        if (len_floats + n > max_floats) break;
        if (len_floats + n > cap_floats) {
            cap_floats *= 2;
            if (cap_floats < len_floats + n) cap_floats = len_floats + n;
            float *nb = (float *)realloc(buf, cap_floats * sizeof(float));
            if (!nb) { free(buf); pclose(fp); return NULL; }
            buf = nb;
        }
        memcpy(buf + len_floats, chunk, n * sizeof(float));
        len_floats += n;
    }
    pclose(fp);
    if (len_floats < 2) { free(buf); return NULL; }
    *out_frames = len_floats / 2;
    return buf;
}

/* -------------------- 8 Distinct Procedural Fallbacks -------------------- */
static float *synth_fallback_pad(int kind, uint64_t *out_frames) {
    float dur_s = (kind == 0) ? 2.4f : (kind == 4 || kind == 5 ? 0.9f : kind == 6 ? 1.3f : 1.5f);
    uint64_t frames = (uint64_t)(DJ_SAMPLE_RATE * dur_s);
    float *pcm = (float *)calloc(frames * 2, sizeof(float));
    if (!pcm) { *out_frames = 0; return NULL; }
    double ph1 = 0.0, ph2 = 0.0, ph3 = 0.0;
    uint32_t rng = 0x13579BDFu + (uint32_t)kind * 7919u;
    for (uint64_t i = 0; i < frames; i++) {
        float t = (float)i / (float)DJ_SAMPLE_RATE;
        float env = 1.0f;
        if (t < 0.005f) env = t / 0.005f;
        if (t > dur_s - 0.10f) env *= (dur_s - t) / 0.10f;
        if (env < 0.0f) env = 0.0f;
        float s = 0.0f;
        if (kind == 0) {
            if (t < 0.42f) {
                float f = 1480.0f * expf(-t * 2.9f) + 220.0f;
                ph1 += 2.0 * PI_D * f / DJ_SAMPLE_RATE;
                s = sinf((float)ph1) * 0.45f * (0.4f + 0.6f * (t / 0.42f));
            } else {
                float et = t - 0.42f;
                rng = rng * 1664525u + 1013904223u;
                float white = ((float)(rng >> 8) / 8388608.0f) - 1.0f;
                float sub_f = 95.0f * expf(-et * 2.1f) + 32.0f;
                ph2 += 2.0 * PI_D * sub_f / DJ_SAMPLE_RATE;
                s = tanhf((sinf((float)ph2) * expf(-et * 1.35f) * 0.95f + white * expf(-et * 3.8f) * 0.72f) * 2.1f) * 0.80f * env;
            }
        } else if (kind == 1) {
            float f = 490.0f * (1.0f + 0.02f * sinf(t * 28.0f));
            ph1 += 2.0 * PI_D * f / DJ_SAMPLE_RATE;
            ph2 += 2.0 * PI_D * (f * 1.25f) / DJ_SAMPLE_RATE;
            ph3 += 2.0 * PI_D * (f * 1.505f) / DJ_SAMPLE_RATE;
            s = tanhf(0.75f * (sinf((float)ph1) + 0.6f * sinf(2.0f * (float)ph1) +
                               0.8f * sinf((float)ph2) + 0.5f * sinf((float)ph3))) * 0.60f * env;
        } else if (kind == 2) {
            float f = 620.0f + 460.0f * sinf(2.0f * PI_F * 2.6f * t);
            ph1 += 2.0 * PI_D * f / DJ_SAMPLE_RATE;
            s = tanhf((sinf((float)ph1) + 0.45f * sinf(3.0f * (float)ph1)) * 1.5f) * 0.52f * env;
        } else if (kind == 3) {
            float f = 310.0f + 380.0f * (0.5f - 0.5f * cosf(2.0f * PI_F * 0.85f * t));
            ph1 += 2.0 * PI_D * f / DJ_SAMPLE_RATE;
            ph2 += 2.0 * PI_D * (f * 1.015f) / DJ_SAMPLE_RATE;
            s = tanhf((sinf((float)ph1) + sinf((float)ph2)) * 1.6f) * 0.50f * env;
        } else if (kind == 4) {
            float f = 180.0f + 2400.0f * powf(t / dur_s, 1.8f);
            ph1 += 2.0 * PI_D * f / DJ_SAMPLE_RATE;
            float chop = 0.55f + 0.45f * sinf(2.0f * PI_F * (12.0f + 35.0f * t) * t);
            s = tanhf(sinf((float)ph1) * 1.9f) * 0.55f * chop * env;
        } else if (kind == 5) {
            float f = 320.0f + 980.0f * fabsf(sinf(2.0f * PI_F * 4.5f * t));
            ph1 += 2.0 * PI_D * f / DJ_SAMPLE_RATE;
            rng = rng * 1664525u + 1013904223u;
            float nz = ((float)(rng >> 8) / 8388608.0f) - 1.0f;
            s = tanhf((sinf((float)ph1) * 0.8f + nz * 0.25f) * 1.7f) * 0.58f * env;
        } else if (kind == 6) {
            float f = 145.0f * expf(-t * 9.5f) + 38.0f;
            ph1 += 2.0 * PI_D * f / DJ_SAMPLE_RATE;
            s = tanhf(sinf((float)ph1) * 2.4f) * expf(-t * 2.2f) * 0.88f * env;
        } else {
            float step = fmodf(t, 0.36f) < 0.18f ? 680.0f : 440.0f;
            ph1 += 2.0 * PI_D * step / DJ_SAMPLE_RATE;
            s = tanhf((sinf((float)ph1) + 0.5f * sinf(2.0f * (float)ph1)) * 1.6f) * 0.50f * env;
        }
        pcm[i * 2] = s;
        pcm[i * 2 + 1] = s;
    }
    *out_frames = frames;
    return pcm;
}

/* -------------------- Lock-Free WAV Recording Writer Thread -------------------- */
static void write_wav_header(FILE *fp, uint32_t data_bytes) {
    uint8_t h[44];
    memcpy(h + 0, "RIFF", 4);
    uint32_t chunk = 36 + data_bytes;
    memcpy(h + 4, &chunk, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    uint32_t sub1 = 16; memcpy(h + 16, &sub1, 4);
    uint16_t afmt = 1; memcpy(h + 20, &afmt, 2);
    uint16_t ch = 2; memcpy(h + 22, &ch, 2);
    uint32_t sr = DJ_SAMPLE_RATE; memcpy(h + 24, &sr, 4);
    uint32_t br = DJ_SAMPLE_RATE * 4; memcpy(h + 28, &br, 4);
    uint16_t ba = 4; memcpy(h + 32, &ba, 2);
    uint16_t bps = 16; memcpy(h + 34, &bps, 2);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &data_bytes, 4);
    fseek(fp, 0, SEEK_SET);
    fwrite(h, 1, 44, fp);
}

static void *rec_writer_worker(void *arg) {
    (void)arg;
    int16_t chunk[4096];
    while (atomic_load(&G.rec_thread_run)) {
        uint32_t w = atomic_load_explicit(&G.rec_w_idx, memory_order_acquire);
        uint32_t r = atomic_load_explicit(&G.rec_r_idx, memory_order_relaxed);
        if (r != w && G.rec_fp) {
            uint32_t n = 0;
            while (r != w && n < 2048) {
                uint32_t idx = r & (DJ_REC_RING_FRAMES - 1);
                chunk[n * 2]     = G.rec_ring[idx * 2];
                chunk[n * 2 + 1] = G.rec_ring[idx * 2 + 1];
                r++; n++;
            }
            atomic_store_explicit(&G.rec_r_idx, r, memory_order_release);
            fwrite(chunk, sizeof(int16_t), (size_t)n * 2, G.rec_fp);
            atomic_fetch_add(&G.rec_frames, n);
        } else {
            usleep(8000);
        }
    }
    if (G.rec_fp) {
        uint32_t w = atomic_load_explicit(&G.rec_w_idx, memory_order_acquire);
        uint32_t r = atomic_load_explicit(&G.rec_r_idx, memory_order_relaxed);
        while (r != w) {
            uint32_t n = 0;
            while (r != w && n < 2048) {
                uint32_t idx = r & (DJ_REC_RING_FRAMES - 1);
                chunk[n * 2]     = G.rec_ring[idx * 2];
                chunk[n * 2 + 1] = G.rec_ring[idx * 2 + 1];
                r++; n++;
            }
            fwrite(chunk, sizeof(int16_t), (size_t)n * 2, G.rec_fp);
            atomic_fetch_add(&G.rec_frames, n);
        }
        uint64_t total_f = atomic_load(&G.rec_frames);
        write_wav_header(G.rec_fp, (uint32_t)(total_f * 4));
        fclose(G.rec_fp);
        G.rec_fp = NULL;
    }
    return NULL;
}

/* -------------------- Voice Counting Helper (fixes MONO x2 flicker & preview leaks!) -------------------- */
static void mark_voice_fading(PolyVoice *v) {
    if (!v->active) return;
    if (v->counted) {
        v->counted = false;
        if (v->pad_index >= 0 && v->pad_index < DJ_MAX_PADS && G.pads[v->pad_index].active_voices > 0) {
            G.pads[v->pad_index].active_voices--;
        } else if (v->pad_index == -1 && G.preview_active_voices > 0) {
            G.preview_active_voices--;
        }
    }
    if (!G.audio_running) {
        v->active = false;
        v->fading_out = false;
    } else {
        v->fading_out = true;
    }
}

static int alloc_voice_slot(void) {
    int slot = -1;
    uint64_t oldest_seq = UINT64_MAX;
    int oldest_slot = 0;
    for (int i = 0; i < DJ_MAX_VOICES; i++) {
        if (!G.voices[i].active) { slot = i; break; }
        if (G.voices[i].start_seq < oldest_seq) {
            oldest_seq = G.voices[i].start_seq;
            oldest_slot = i;
        }
    }
    if (slot < 0) {
        slot = oldest_slot;
        mark_voice_fading(&G.voices[slot]);
        G.voices[slot].active = false;
        G.voices[slot].fading_out = false;
    }
    return slot;
}

/* -------------------- Real-time CoreAudio Render Callback -------------------- */
static inline void compute_xf_gains(float xf_signed, int32_t curve, float *out_a, float *out_b) {
    float xf = (xf_signed + 1.0f) * 0.5f;
    if (xf < 0.0f) xf = 0.0f; if (xf > 1.0f) xf = 1.0f;
    if (curve == 1) {
        *out_a = (xf > 0.92f) ? (1.0f - (xf - 0.92f) / 0.08f) : 1.0f;
        *out_b = (xf < 0.08f) ? (xf / 0.08f) : 1.0f;
    } else if (curve == 2) {
        /* Concave Dip curve */
        float a = 1.0f - xf;
        float b = xf;
        *out_a = a * a;
        *out_b = b * b;
    } else {
        *out_a = cosf(xf * PI_F * 0.5f);
        *out_b = sinf(xf * PI_F * 0.5f);
    }
}

static OSStatus audio_render_cb(void *inRefCon, AudioUnitRenderActionFlags *ioActionFlags,
                                const AudioTimeStamp *inTimeStamp, UInt32 inBusNumber,
                                UInt32 inNumberFrames, AudioBufferList *ioData) {
    (void)inRefCon; (void)ioActionFlags; (void)inTimeStamp; (void)inBusNumber;
    float *out = (float *)ioData->mBuffers[0].mData;
    memset(out, 0, inNumberFrames * 2 * sizeof(float));

    /* All UI/waveform/getter contention removed + PTHREAD_PRIO_INHERIT: spin briefly then lock cleanly so ZERO audio buffer ever drops to silence! */
    if (pthread_mutex_trylock(&G.audio_mu) != 0) {
        int locked = 0;
        for (int s = 0; s < 64; s++) {
            if (pthread_mutex_trylock(&G.audio_mu) == 0) { locked = 1; break; }
        }
        if (!locked) pthread_mutex_lock(&G.audio_mu);
    }

    float deck_peak_l[2] = {0.0f, 0.0f};
    float deck_peak_r[2] = {0.0f, 0.0f};
    float m_peak_l = 0.0f, m_peak_r = 0.0f;
    bool rec_on = atomic_load_explicit(&G.recording, memory_order_relaxed);
    uint32_t rec_w = atomic_load_explicit(&G.rec_w_idx, memory_order_relaxed);
    uint32_t rec_r = atomic_load_explicit(&G.rec_r_idx, memory_order_acquire);

    const float xf_alpha = (G.xf_curve == 1) ? 0.045f : 0.006f;

    for (UInt32 i = 0; i < inNumberFrames; i++) {
        G.xf_cur += (G.crossfader - G.xf_cur) * xf_alpha;
        G.master_cur += (G.master_vol - G.master_cur) * 0.004f;
        G.sb_master_cur += (G.sb_master_vol - G.sb_master_cur) * 0.004f;

        float xf_a = 1.0f, xf_b = 1.0f;
        compute_xf_gains(G.xf_cur, G.xf_curve, &xf_a, &xf_b);
        float deck_xf[2] = {xf_a, xf_b};

        float mix_l = 0.0f, mix_r = 0.0f;

        for (int di = 0; di < 2; di++) {
            Deck *d = &G.decks[di];
            d->gain_cur += (d->gain - d->gain_cur) * 0.0045f;
            if (!d->active || !d->active->pcm || d->active->frames < 8) continue;

            double rate = 0.0;
            float env_gain = 1.0f;
            bool should_render = false;

            if (d->scrub_active) {
                const double kp = 0.00425;
                const double alpha = 0.0170;
                double err = d->scrub_target - d->pos;
                double target_vel = fmax(-8.0, fmin(8.0, err * kp));
                d->scrub_vel += (target_vel - d->scrub_vel) * alpha;
                rate = d->scrub_vel;
                float ar = fabsf((float)rate);
                float target_env = ar > 0.003f ? fminf(1.0f, (ar - 0.003f) * 28.0f) : 0.0f;
                d->scrub_env += (target_env - d->scrub_env) * 0.025f;
                env_gain = d->scrub_env;
                should_render = true;
            } else if (d->playing) {
                double target_rate = fmax(0.25, fmin(2.0, 1.0 + (double)d->pitch + (double)d->nudge));
                d->scrub_vel += (target_rate - d->scrub_vel) * 0.0035;
                rate = d->scrub_vel;
                d->scrub_env += (1.0f - d->scrub_env) * 0.025f;
                env_gain = d->scrub_env;
                should_render = true;
            } else if (d->scrub_env > 0.0005f) {
                d->scrub_vel *= 0.994;
                rate = d->scrub_vel;
                d->scrub_env *= 0.985f;
                env_gain = d->scrub_env;
                should_render = true;
            } else {
                d->scrub_vel = 0.0;
                d->scrub_env = 0.0f;
            }

            if (!should_render) continue;

            if (d->pos < 1.0) {
                d->pos = 1.0;
                if (rate < 0.0) rate = 0.0;
            }
            if (d->pos >= (double)(d->active->frames - 3)) {
                d->pos = (double)(d->active->frames - 3);
                if (!d->scrub_active) d->playing = false;
                if (rate > 0.0) rate = 0.0;
            }

            const float *p = d->active->pcm;
            uint64_t frames = d->active->frames;
            float l = 0.0f, r = 0.0f;

            /* Guarded WSOLA Key Lock (settled forward playback only + correlation-compensated OLA!) */
            bool use_kl = d->key_lock && !d->scrub_active && d->playing &&
                          fabsf(d->pitch) > 0.002f && rate > 0.45 &&
                          fabs(rate - (1.0 + (double)d->pitch + (double)d->nudge)) < 0.08;
            if (use_kl != d->kl_was_active) {
                d->kl_was_active = use_kl;
                if (d->playing) {
                    d->xfade_pos = d->pos;
                    d->xfade_rem = 240;
                    d->xfade_rate = rate;
                }
            }
            if (use_kl) {
                const double G_LEN = 2560.0;
                if (!d->kl_inited) {
                    d->kl_grain_phase = 0.0;
                    d->kl_read_a = d->pos;
                    d->kl_read_b = d->pos;
                    d->kl_corr_a = 1.0f;
                    d->kl_corr_b = 1.0f;
                    d->kl_inited = true;
                }
                double pa = d->kl_grain_phase;
                double pb = pa + 0.5;
                if (pb >= 1.0) pb -= 1.0;
                float wa = 0.5f - 0.5f * cosf((float)(2.0 * PI_D * pa));
                float wb = 0.5f - 0.5f * cosf((float)(2.0 * PI_D * pb));
                float la, ra, lb, rb;
                sample_hermite_stereo(p, frames, d->kl_read_a, &la, &ra);
                sample_hermite_stereo(p, frames, d->kl_read_b, &lb, &rb);
                float r_blend = 0.5f * (d->kl_corr_a + d->kl_corr_b);
                float pnorm = 1.0f / sqrtf(fmaxf(0.32f, wa * wa + wb * wb + 2.0f * r_blend * wa * wb));
                l = (la * wa + lb * wb) * pnorm;
                r = (ra * wa + rb * wb) * pnorm;

                d->kl_read_a += 1.0;
                d->kl_read_b += 1.0;
                double prev_pa = pa;
                d->kl_grain_phase += 1.0 / G_LEN;
                if (d->kl_grain_phase >= 1.0) {
                    d->kl_grain_phase -= 1.0;
                    d->kl_read_a = wsola_align_pos(p, frames, d->kl_read_b, d->pos, &d->kl_corr_a);
                }
                if (prev_pa < 0.5 && d->kl_grain_phase >= 0.5) {
                    d->kl_read_b = wsola_align_pos(p, frames, d->kl_read_a, d->pos, &d->kl_corr_b);
                }
            } else {
                d->kl_inited = false;
                sample_hermite_stereo(p, frames, d->pos, &l, &r);
            }

            if (d->xfade_rem > 0) {
                float ol, or_;
                sample_hermite_stereo(p, frames, d->xfade_pos, &ol, &or_);
                float t = (float)d->xfade_rem / 240.0f;
                l = l * (1.0f - t) + ol * t;
                r = r * (1.0f - t) + or_ * t;
                d->xfade_pos += d->xfade_rate;
                d->xfade_rem--;
            }

            double abs_r = fabs(rate);
            if (d->scrub_active && abs_r > 1.05) {
                float aa_alpha = fminf(1.0f, 1.0f / (float)abs_r);
                d->aa_l += (l - d->aa_l) * aa_alpha;
                d->aa_r += (r - d->aa_r) * aa_alpha;
                l = d->aa_l;
                r = d->aa_r;
            } else {
                d->aa_l = l;
                d->aa_r = r;
            }

            /* Phase-Compensated 3-Band LR4 Isolator + Bipolar Channel HPF/LPF Filter! */
            float tl = eq_val_to_gain(d->eq_low, d->kill_low);
            float tm = eq_val_to_gain(d->eq_mid, d->kill_mid);
            float th = eq_val_to_gain(d->eq_high, d->kill_high);
            iso3_process(&d->iso, l, r, tl, tm, th, &l, &r);
            color_filter_process(&d->color_flt, d->filter_val, &l, &r);

            float g = d->gain_cur * env_gain;
            l *= g; r *= g;
            float al = fabsf(l), ar = fabsf(r);
            if (al > deck_peak_l[di]) deck_peak_l[di] = al;
            if (ar > deck_peak_r[di]) deck_peak_r[di] = ar;

            mix_l += l * deck_xf[di];
            mix_r += r * deck_xf[di];

            d->pos += rate;
            if (!d->scrub_active && d->loop_active && d->loop_end > d->loop_start + 400.0 && d->pos >= d->loop_end) {
                double wrapped = d->loop_start + (d->pos - d->loop_end);
                d->xfade_pos = d->pos;
                d->xfade_rem = 240;
                d->xfade_rate = rate;
                d->pos = wrapped;
                d->kl_inited = false;
            }
        }

        /* Soundboard Mixer (8 pads, 64 POLY voices or clickless MONO choke!) */
        for (int pi = 0; pi < DJ_MAX_PADS; pi++) {
            G.pads[pi].vol_cur += (G.pads[pi].volume - G.pads[pi].vol_cur) * 0.004f;
        }
        float sb_l = 0.0f, sb_r = 0.0f;
        for (int vi = 0; vi < DJ_MAX_VOICES; vi++) {
            PolyVoice *v = &G.voices[vi];
            if (!v->active) continue;
            uint64_t idx = (uint64_t)v->pos;
            if (!v->pcm || idx >= v->frames || (v->fading_out && v->fade_gain <= 0.001f)) {
                if (v->counted) {
                    v->counted = false;
                    if (v->pad_index >= 0 && v->pad_index < DJ_MAX_PADS && G.pads[v->pad_index].active_voices > 0) {
                        G.pads[v->pad_index].active_voices--;
                    } else if (v->pad_index == -1 && G.preview_active_voices > 0) {
                        G.preview_active_voices--;
                    }
                }
                v->active = false;
                v->fading_out = false;
                continue;
            }
            float pad_vol = (v->pad_index >= 0 && v->pad_index < DJ_MAX_PADS) ? G.pads[v->pad_index].vol_cur : 0.85f;
            float vg = pad_vol * v->fade_gain;
            if (v->fading_out) v->fade_gain *= 0.985f;
            sb_l += v->pcm[idx * 2] * vg;
            sb_r += v->pcm[idx * 2 + 1] * vg;
            v->pos += 1.0;
        }
        sb_l = tanhf(sb_l * G.sb_master_cur * 0.78f) * 1.12f;
        sb_r = tanhf(sb_r * G.sb_master_cur * 0.78f) * 1.12f;
        mix_l += sb_l;
        mix_r += sb_r;

        /* 64-Sample (1.33 ms) Transparent Lookahead Master Peak Limiter with Sliding Peak Hold */
        mix_l *= G.master_cur;
        mix_r *= G.master_cur;
        float mp = fmaxf(fabsf(mix_l), fabsf(mix_r));
        uint32_t li = G.lim_idx;
        G.lim_peak_buf[li] = mp;
        float win_peak = mp;
        for (uint32_t k = 0; k < DJ_LIM_LOOKAHEAD; k++) {
            if (G.lim_peak_buf[k] > win_peak) win_peak = G.lim_peak_buf[k];
        }
        float tgt_lim = (win_peak > 0.89f) ? (0.89f / win_peak) : 1.0f;
        if (tgt_lim < G.master_lim_gain) G.master_lim_gain += (tgt_lim - G.master_lim_gain) * 0.14f;
        else G.master_lim_gain += (tgt_lim - G.master_lim_gain) * 0.00055f;

        float del_l = G.lim_buf_l[li];
        float del_r = G.lim_buf_r[li];
        G.lim_buf_l[li] = mix_l;
        G.lim_buf_r[li] = mix_r;
        G.lim_idx = (li + 1) & (DJ_LIM_LOOKAHEAD - 1);

        float out_l = del_l * G.master_lim_gain;
        float out_r = del_r * G.master_lim_gain;
        if (out_l > 0.995f) out_l = 0.995f; if (out_l < -0.995f) out_l = -0.995f;
        if (out_r > 0.995f) out_r = 0.995f; if (out_r < -0.995f) out_r = -0.995f;

        if (fabsf(out_l) > m_peak_l) m_peak_l = fabsf(out_l);
        if (fabsf(out_r) > m_peak_r) m_peak_r = fabsf(out_r);

        out[i * 2] = out_l;
        out[i * 2 + 1] = out_r;

        if (rec_on && (rec_w - rec_r) < (DJ_REC_RING_FRAMES - 1)) {
            uint32_t ridx = rec_w & (DJ_REC_RING_FRAMES - 1);
            int32_t il = (int32_t)(out_l * 32767.0f);
            int32_t ir = (int32_t)(out_r * 32767.0f);
            if (il > 32767) il = 32767; if (il < -32768) il = -32768;
            if (ir > 32767) ir = 32767; if (ir < -32768) ir = -32768;
            G.rec_ring[ridx * 2] = (int16_t)il;
            G.rec_ring[ridx * 2 + 1] = (int16_t)ir;
            rec_w++;
        }
    }

    if (rec_on) {
        atomic_store_explicit(&G.rec_w_idx, rec_w, memory_order_release);
    }

    float dt = (float)inNumberFrames / (float)DJ_SAMPLE_RATE;
    float nudge_decay = expf(-dt / 0.060f);
    float vu_decay = expf(-dt / 0.160f);

    for (int di = 0; di < 2; di++) {
        G.decks[di].nudge *= nudge_decay;
        if (fabsf(G.decks[di].nudge) < 0.0005f) G.decks[di].nudge = 0.0f;
        G.decks[di].vu_raw_l = fmaxf(deck_peak_l[di], G.decks[di].vu_raw_l * vu_decay);
        G.decks[di].vu_raw_r = fmaxf(deck_peak_r[di], G.decks[di].vu_raw_r * vu_decay);
        G.decks[di].vu_l = peak_to_dbfs_norm(G.decks[di].vu_raw_l);
        G.decks[di].vu_r = peak_to_dbfs_norm(G.decks[di].vu_raw_r);
        sync_deck_atomics(&G.decks[di]);
    }
    G.master_raw_l = fmaxf(m_peak_l, G.master_raw_l * vu_decay);
    G.master_raw_r = fmaxf(m_peak_r, G.master_raw_r * vu_decay);
    G.master_vu_l = peak_to_dbfs_norm(G.master_raw_l);
    G.master_vu_r = peak_to_dbfs_norm(G.master_raw_r);
    atomic_store_f32(&G.a_master_vu_l, G.master_vu_l);
    atomic_store_f32(&G.a_master_vu_r, G.master_vu_r);
    sync_sb_atomics();

    pthread_mutex_unlock(&G.audio_mu);
    return noErr;
}

static void start_coreaudio(void) {
    /* Request clean 512-frame IO buffer on default CoreAudio output device so AUHAL never starves at 128 frames */
    AudioObjectPropertyAddress dev_addr = {
        kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    AudioDeviceID out_dev = kAudioObjectUnknown;
    UInt32 dev_sz = sizeof(out_dev);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &dev_addr, 0, NULL, &dev_sz, &out_dev) == noErr &&
        out_dev != kAudioObjectUnknown) {
        AudioObjectPropertyAddress buf_addr = {
            kAudioDevicePropertyBufferFrameSize,
            kAudioObjectPropertyScopeOutput,
            kAudioObjectPropertyElementMain
        };
        UInt32 cur_buf = 0, bsz = sizeof(cur_buf);
        if (AudioObjectGetPropertyData(out_dev, &buf_addr, 0, NULL, &bsz, &cur_buf) == noErr && cur_buf < 512) {
            UInt32 want = 512;
            AudioObjectSetPropertyData(out_dev, &buf_addr, 0, NULL, sizeof(want), &want);
        }
    }

    AudioComponentDescription desc;
    memset(&desc, 0, sizeof(desc));
    desc.componentType = kAudioUnitType_Output;
    desc.componentSubType = kAudioUnitSubType_DefaultOutput;
    desc.componentManufacturer = kAudioUnitManufacturer_Apple;
    AudioComponent comp = AudioComponentFindNext(NULL, &desc);
    if (!comp) return;
    if (AudioComponentInstanceNew(comp, &G.output_unit) != noErr) return;

    UInt32 max_frames = 4096;
    AudioUnitSetProperty(G.output_unit, kAudioUnitProperty_MaximumFramesPerSlice,
                         kAudioUnitScope_Global, 0, &max_frames, sizeof(max_frames));

    AudioStreamBasicDescription fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.mSampleRate = DJ_SAMPLE_RATE;
    fmt.mFormatID = kAudioFormatLinearPCM;
    fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    fmt.mBytesPerPacket = 8;
    fmt.mFramesPerPacket = 1;
    fmt.mBytesPerFrame = 8;
    fmt.mChannelsPerFrame = 2;
    fmt.mBitsPerChannel = 32;
    AudioUnitSetProperty(G.output_unit, kAudioUnitProperty_StreamFormat,
                         kAudioUnitScope_Input, 0, &fmt, sizeof(fmt));

    AURenderCallbackStruct cb;
    cb.inputProc = audio_render_cb;
    cb.inputProcRefCon = NULL;
    AudioUnitSetProperty(G.output_unit, kAudioUnitProperty_SetRenderCallback,
                         kAudioUnitScope_Input, 0, &cb, sizeof(cb));

    if (AudioUnitInitialize(G.output_unit) == noErr && AudioOutputUnitStart(G.output_unit) == noErr) {
        G.audio_running = true;
    }
}

/* -------------------- Background Deck Loader Thread -------------------- */
typedef struct {
    int32_t deck_idx;
    char path[DJ_STR_PATH];
    char title[DJ_STR_SHORT];
    char artist[DJ_STR_SHORT];
    char genre[64];
    bool is_youtube;
    char yt_id[32];
    char yt_search_query[DJ_STR_PATH];
} LoadJob;

static void *deck_load_worker(void *arg) {
    LoadJob *job = (LoadJob *)arg;
    int di = job->deck_idx;
    char local_path[DJ_STR_PATH];
    str_copy(local_path, sizeof(local_path), job->path);

    if (job->is_youtube && !job->path[0] && job->yt_search_query[0]) {
        pthread_mutex_lock(&G.ui_mu);
        str_copy(G.decks[di].load_status, sizeof(G.decks[di].load_status), "Matching Spotify -> YouTube...");
        pthread_mutex_unlock(&G.ui_mu);
        char esc_q[512];
        shell_escape(job->yt_search_query, esc_q, sizeof(esc_q));
        char cmd[2048];
        snprintf(cmd, sizeof(cmd),
                 "python3 -c \""
                 "import subprocess, json, sys\n"
                 "q = sys.argv[1]\n"
                 "p = json.dumps({'context':{'client':{'clientName':'WEB','clientVersion':'2.20241201.01.00'}},'query':q})\n"
                 "out = subprocess.check_output(['/usr/bin/curl','-4','--compressed','-fsSL','--max-time','6','-H','Content-Type: application/json','-d',p,'https://www.youtube.com/youtubei/v1/search'], stderr=subprocess.DEVNULL)\n"
                 "d = json.loads(out)\n"
                 "def walk(o):\n"
                 "  if isinstance(o, dict):\n"
                 "    if 'videoRenderer' in o: return o['videoRenderer'].get('videoId','')\n"
                 "    for v in o.values():\n"
                 "      r = walk(v)\n"
                 "      if r: return r\n"
                 "  elif isinstance(o, list):\n"
                 "    for v in o:\n"
                 "      r = walk(v)\n"
                 "      if r: return r\n"
                 "  return ''\n"
                 "print(walk(d))\n"
                 "\" %s 2>/dev/null",
                 esc_q);
        FILE *fp = popen(cmd, "r");
        if (fp) {
            char vid[64] = "";
            if (fgets(vid, sizeof(vid), fp)) {
                size_t l = strlen(vid);
                while (l > 0 && (vid[l - 1] == '\n' || vid[l - 1] == '\r')) vid[--l] = '\0';
                if (strlen(vid) == 11) {
                    str_copy(job->yt_id, sizeof(job->yt_id), vid);
                    snprintf(job->path, sizeof(job->path), "https://www.youtube.com/watch?v=%s", vid);
                }
            }
            pclose(fp);
        }
    }

    if (job->is_youtube) {
        pthread_mutex_lock(&G.ui_mu);
        str_copy(G.decks[di].load_status, sizeof(G.decks[di].load_status), "Downloading YouTube audio...");
        pthread_mutex_unlock(&G.ui_mu);

        char yt_dir[DJ_STR_PATH];
        snprintf(yt_dir, sizeof(yt_dir), "%s/yt", G.cache_dir);
        ensure_dir(yt_dir);
        char safe_id[64];
        if (job->yt_id[0]) str_copy(safe_id, sizeof(safe_id), job->yt_id);
        else snprintf(safe_id, sizeof(safe_id), "yt_%llu", (unsigned long long)time(NULL));

        static const char *yt_exts[] = { "m4a", "mp3", "webm", "opus", "aac", "mp4" };
        bool cached = false;
        struct stat st;
        for (size_t ei = 0; ei < sizeof(yt_exts) / sizeof(yt_exts[0]); ei++) {
            snprintf(local_path, sizeof(local_path), "%s/%s.%s", yt_dir, safe_id, yt_exts[ei]);
            if (stat(local_path, &st) == 0 && st.st_size > 4096) {
                cached = true;
                break;
            }
        }
        if (!cached) {
            char esc_yt[DJ_STR_PATH * 2], esc_url[DJ_STR_PATH * 2], esc_out[DJ_STR_PATH * 2];
            shell_escape(G.yt_dlp_path, esc_yt, sizeof(esc_yt));
            shell_escape(job->path, esc_url, sizeof(esc_url));
            char out_tmpl[DJ_STR_PATH];
            snprintf(out_tmpl, sizeof(out_tmpl), "%s/%s.%%(ext)s", yt_dir, safe_id);
            shell_escape(out_tmpl, esc_out, sizeof(esc_out));

            char js_arg[DJ_STR_PATH + 32] = "";
            if (G.node_path[0]) {
                char esc_node[DJ_STR_PATH * 2];
                char spec[DJ_STR_PATH + 16];
                snprintf(spec, sizeof(spec), "node:%s", G.node_path);
                shell_escape(spec, esc_node, sizeof(esc_node));
                snprintf(js_arg, sizeof(js_arg), "--js-runtimes %s", esc_node);
            }

            /* Stream direct m4a/bestaudio with IPv4 + 4 concurrent fragments (no redundant MP3 transcode!) */
            char cmd[DJ_STR_PATH * 6];
            snprintf(cmd, sizeof(cmd),
                     "%s -4 --no-playlist --no-warnings --concurrent-fragments 4 --socket-timeout 8 %s "
                     "-f \"bestaudio[ext=m4a]/bestaudio\" -o %s %s >/dev/null 2>&1",
                     esc_yt, js_arg, esc_out, esc_url);
            int rc = system(cmd);
            (void)rc;
            for (size_t ei = 0; ei < sizeof(yt_exts) / sizeof(yt_exts[0]); ei++) {
                snprintf(local_path, sizeof(local_path), "%s/%s.%s", yt_dir, safe_id, yt_exts[ei]);
                if (stat(local_path, &st) == 0 && st.st_size > 4096) {
                    cached = true;
                    break;
                }
            }
            if (!cached) {
                pthread_mutex_lock(&G.ui_mu);
                str_copy(G.decks[di].load_status, sizeof(G.decks[di].load_status), "YouTube stream failed (check net/yt-dlp)");
                pthread_mutex_unlock(&G.ui_mu);
                pthread_mutex_lock(&G.audio_mu);
                G.decks[di].loading = false;
                atomic_store_explicit(&G.decks[di].a_loading, false, memory_order_relaxed);
                pthread_mutex_unlock(&G.audio_mu);
                free(job);
                return NULL;
            }
        }
    }

    pthread_mutex_lock(&G.ui_mu);
    str_copy(G.decks[di].load_status, sizeof(G.decks[di].load_status), "Analyzing 8192-bin RGB & BPM...");
    pthread_mutex_unlock(&G.ui_mu);

    uint64_t frames = 0;
    float *pcm = decode_file_ffmpeg(local_path, &frames);
    if (!pcm || frames < 100) {
        pthread_mutex_lock(&G.ui_mu);
        str_copy(G.decks[di].load_status, sizeof(G.decks[di].load_status), "Load / decode failed");
        pthread_mutex_unlock(&G.ui_mu);
        pthread_mutex_lock(&G.audio_mu);
        G.decks[di].loading = false;
        atomic_store_explicit(&G.decks[di].a_loading, false, memory_order_relaxed);
        pthread_mutex_unlock(&G.audio_mu);
        free(job);
        return NULL;
    }

    AudioTrackBuf *tb = (AudioTrackBuf *)calloc(1, sizeof(AudioTrackBuf));
    atomic_init(&tb->refcount, 1);
    tb->pcm = pcm;
    tb->frames = frames;
    tb->norm_peak = 1.0f;
    str_copy(tb->path, sizeof(tb->path), local_path);
    infer_metadata_from_path(local_path, tb->title, sizeof(tb->title), tb->artist, sizeof(tb->artist),
                             tb->genre, sizeof(tb->genre), &tb->bpm, &tb->camelot_num, &tb->camelot_maj);
    if (job->title[0]) str_copy(tb->title, sizeof(tb->title), job->title);
    if (job->artist[0]) str_copy(tb->artist, sizeof(tb->artist), job->artist);
    if (job->genre[0]) str_copy(tb->genre, sizeof(tb->genre), job->genre);

    analyze_track_dsp(tb);

    pthread_mutex_lock(&G.data_mu);
    for (int i = 0; i < G.lib_count; i++) {
        if (strcmp(G.lib[i].path, job->path) == 0 || strcmp(G.lib[i].path, local_path) == 0) {
            G.lib[i].bpm = tb->bpm;
            G.lib[i].camelot_num = tb->camelot_num;
            G.lib[i].camelot_maj = tb->camelot_maj;
            G.lib[i].duration_sec = (float)frames / (float)DJ_SAMPLE_RATE;
            atomic_fetch_add(&G.lib_gen, 1);
        }
    }
    pthread_mutex_unlock(&G.data_mu);

    /* Retain an extra ref for ui_active BEFORE swapping so UI thread NEVER needs audio_mu! */
    track_buf_retain(tb);

    pthread_mutex_lock(&G.audio_mu);
    AudioTrackBuf *old = G.decks[di].active;
    tb->generation = old ? old->generation + 1 : 1;
    G.decks[di].active = tb;
    G.decks[di].playing = false;
    G.decks[di].loading = false;
    G.decks[di].synced = false;
    G.decks[di].scrub_active = false;
    G.decks[di].scrub_vel = 0.0;
    G.decks[di].scrub_env = 0.0f;
    G.decks[di].xfade_rem = 0;
    G.decks[di].kl_inited = false;
    G.decks[di].kl_was_active = false;
    double start_frame = (double)tb->first_beat_sec * (double)DJ_SAMPLE_RATE;
    if (start_frame < 0.0 || start_frame >= (double)(tb->frames - 1000)) start_frame = 0.0;
    G.decks[di].pos = start_frame;
    G.decks[di].cue_main = start_frame;
    G.decks[di].pitch = 0.0f;
    G.decks[di].nudge = 0.0f;
    for (int c = 0; c < DJ_MAX_CUES; c++) G.decks[di].hot_cues[c] = -1.0;
    G.decks[di].loop_active = false;
    G.decks[di].loop_beats = 4;
    sync_deck_atomics(&G.decks[di]);
    pthread_mutex_unlock(&G.audio_mu);

    pthread_mutex_lock(&G.ui_mu);
    AudioTrackBuf *old_ui = G.decks[di].ui_active;
    G.decks[di].ui_active = tb;
    str_copy(G.decks[di].load_status, sizeof(G.decks[di].load_status), "Ready");
    pthread_mutex_unlock(&G.ui_mu);

    track_buf_release(old);
    track_buf_release(old_ui);
    free(job);
    return NULL;
}

/* -------------------- Library Scanner & Instant FSEvents SoFTTSeek Live Sync -------------------- */
static int check_softtseek_live_status(const char *home) {
    char app_sup[DJ_STR_PATH], lock_p[DJ_STR_PATH];
    snprintf(app_sup, sizeof(app_sup), "%s/Library/Application Support/SoFTTSeek", home);
    snprintf(lock_p, sizeof(lock_p), "%s/SingletonLock", app_sup);
    char target[DJ_STR_PATH];
    ssize_t rl = readlink(lock_p, target, sizeof(target) - 1);
    if (rl > 0) {
        target[rl] = '\0';
        char *dash = strrchr(target, '-');
        if (dash && isdigit((unsigned char)dash[1])) {
            pid_t pid = (pid_t)atoi(dash + 1);
            if (pid > 1 && kill(pid, 0) == 0) return 2; /* LIVE Running */
        }
    }
    struct stat st;
    if ((G.softtseek_dir[0] && stat(G.softtseek_dir, &st) == 0) ||
        (G.softtseek_root_dir[0] && stat(G.softtseek_root_dir, &st) == 0) ||
        stat("/Applications/SoFTTSeek.app", &st) == 0) {
        return 1; /* Installed / Synced */
    }
    return 0;
}

static void scan_dir_recursive(const char *dir, int32_t source, int depth) {
    if (depth > 8 || !dir || !dir[0]) return;
    DIR *dp = opendir(dir);
    if (!dp) return;
    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char full[DJ_STR_PATH];
        snprintf(full, sizeof(full), "%s/%s", dir, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (source == 1 && (strstr(full, "/SoFTTSeek") || strstr(full, "Audio Music Apps") ||
                                strstr(full, "Logic") || strstr(full, "GarageBand") ||
                                strstr(full, "BloodDJ-Recordings") || strstr(full, "Sanguine-Recordings") ||
                                strstr(full, "Redwax-Recordings"))) continue;
            scan_dir_recursive(full, source, depth + 1);
        } else if (S_ISREG(st.st_mode) && st.st_size > 1024 && has_audio_ext(ent->d_name)) {
            /* Zero-lag write stability check: if modified within the last second, confirm size settled over 120ms */
            time_t now_t = time(NULL);
            if (now_t - st.st_mtime < 1) {
                off_t sz0 = st.st_size;
                usleep(120000);
                if (stat(full, &st) != 0 || st.st_size != sz0) continue;
            }
            float est_dur = (float)st.st_size / 32000.0f;
            if (est_dur < 10.0f) est_dur = 180.0f;
            pthread_mutex_lock(&G.data_mu);
            bool dup = false;
            for (int i = 0; i < G.lib_count; i++) {
                if (strcmp(G.lib[i].path, full) == 0) {
                    if (source == 0 && G.lib[i].source != 0) {
                        G.lib[i].source = 0;
                        atomic_fetch_add(&G.lib_gen, 1);
                    }
                    dup = true;
                    break;
                }
            }
            if (!dup && G.lib_count < DJ_MAX_TRACKS) {
                LibraryEntry *e = &G.lib[G.lib_count++];
                memset(e, 0, sizeof(*e));
                str_copy(e->path, sizeof(e->path), full);
                e->source = source;
                infer_metadata_from_path(full, e->title, sizeof(e->title), e->artist, sizeof(e->artist),
                                         e->genre, sizeof(e->genre), &e->bpm, &e->camelot_num, &e->camelot_maj);
                e->duration_sec = est_dur;
                atomic_fetch_add(&G.lib_gen, 1);
            }
            pthread_mutex_unlock(&G.data_mu);
        }
    }
    closedir(dp);
}

static void prune_missing_library_entries(void) {
    pthread_mutex_lock(&G.data_mu);
    int32_t w = 0;
    bool changed = false;
    for (int32_t i = 0; i < G.lib_count; i++) {
        struct stat st;
        if (stat(G.lib[i].path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 1024) {
            if (w != i) G.lib[w] = G.lib[i];
            w++;
        } else {
            changed = true;
        }
    }
    if (changed) {
        G.lib_count = w;
        atomic_fetch_add(&G.lib_gen, 1);
    }
    pthread_mutex_unlock(&G.data_mu);
}

static void add_ss_extra_dir(const char *p) {
    if (!p || !p[0]) return;
    if (strcmp(p, G.softtseek_dir) == 0 || strcmp(p, G.softtseek_root_dir) == 0) return;
    for (int i = 0; i < G.ss_extra_count; i++) {
        if (strcmp(G.ss_extra_dirs[i], p) == 0) return;
    }
    if (G.ss_extra_count < 12) {
        str_copy(G.ss_extra_dirs[G.ss_extra_count++], DJ_STR_PATH, p);
    }
}

static void detect_softtseek_dir(void) {
    const char *home = getenv("HOME");
    if (!home) home = "/Users/admin";
    snprintf(G.softtseek_dir, sizeof(G.softtseek_dir), "%s/Downloads/SoFTTSeek/Audio", home);
    snprintf(G.softtseek_root_dir, sizeof(G.softtseek_root_dir), "%s/Downloads/SoFTTSeek", home);
    G.ss_extra_count = 0;

    char cmd[DJ_STR_PATH * 3];
    snprintf(cmd, sizeof(cmd),
             "python3 -c \"import sqlite3,json,os; "
             "sp=os.path.expanduser('~/Library/Application Support/SoFTTSeek/softtseek.db'); "
             "lp=os.path.expanduser('~/Library/Application Support/SoFTTSeek/library.db'); "
             "ad=''; dp=''; ex=[]; "
             "try:\n"
             "  c=sqlite3.connect('file:'+sp+'?mode=ro',uri=True); "
             "  r=c.execute(\\\"SELECT value FROM settings WHERE key='app_settings'\\\").fetchone(); "
             "  d=json.loads(r[0]) if r else {}; "
             "  ad=d.get('audioDownloadPath','') or ''; dp=d.get('downloadPath','') or ''; "
             "  ex.extend(d.get('sharedFolders') or []); "
             "except Exception: pass\n"
             "try:\n"
             "  c2=sqlite3.connect('file:'+lp+'?mode=ro',uri=True); "
             "  r2=c2.execute(\\\"SELECT library_folder, audio_folders FROM library_settings WHERE id=1\\\").fetchone(); "
             "  if r2:\n"
             "    if r2[0]: ex.append(r2[0])\n"
             "    if r2[1]:\n"
             "      af=json.loads(r2[1]) if r2[1].strip().startswith('[') else [r2[1]]; "
             "      ex.extend([str(x) for x in af if x])\n"
             "except Exception: pass\n"
             "print(ad + '\\t' + dp + '\\t' + '|'.join([str(x) for x in ex if x]))\" 2>/dev/null");
    FILE *fp = popen(cmd, "r");
    if (fp) {
        char line[DJ_STR_PATH * 4];
        if (fgets(line, sizeof(line), fp)) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            char *t1 = strchr(line, '\t');
            char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
            if (t1) *t1 = '\0';
            if (t2) *t2 = '\0';
            if (line[0]) str_copy(G.softtseek_dir, sizeof(G.softtseek_dir), line);
            if (t1 && t1[1]) str_copy(G.softtseek_root_dir, sizeof(G.softtseek_root_dir), t1 + 1);
            if (t2 && t2[1]) {
                char *savep = NULL;
                for (char *tok = strtok_r(t2 + 1, "|", &savep); tok; tok = strtok_r(NULL, "|", &savep)) {
                    add_ss_extra_dir(tok);
                }
            }
        }
        pclose(fp);
    }
}

static void sync_library_once(bool refresh_db) {
    const char *home = getenv("HOME");
    if (!home) home = "/Users/admin";
    if (refresh_db) detect_softtseek_dir();
    atomic_store_explicit(&G.softtseek_status, check_softtseek_live_status(home), memory_order_relaxed);
    prune_missing_library_entries();
    scan_dir_recursive(G.softtseek_dir, 0, 0);
    if (G.softtseek_root_dir[0] && strcmp(G.softtseek_root_dir, G.softtseek_dir) != 0) {
        scan_dir_recursive(G.softtseek_root_dir, 0, 0);
    }
    for (int i = 0; i < G.ss_extra_count; i++) {
        scan_dir_recursive(G.ss_extra_dirs[i], 0, 0);
    }

    char music_dir[DJ_STR_PATH], dl_dir[DJ_STR_PATH];
    snprintf(music_dir, sizeof(music_dir), "%s/Music", home);
    snprintf(dl_dir, sizeof(dl_dir), "%s/Downloads", home);
    scan_dir_recursive(music_dir, 1, 0);
    scan_dir_recursive(dl_dir, 1, 1);
}

static void fs_events_callback(ConstFSEventStreamRef streamRef, void *clientCallBackInfo,
                               size_t numEvents, void *eventPaths,
                               const FSEventStreamEventFlags eventFlags[],
                               const FSEventStreamEventId eventIds[]) {
    (void)streamRef; (void)clientCallBackInfo; (void)numEvents;
    (void)eventPaths; (void)eventFlags; (void)eventIds;
    pthread_mutex_lock(&G.watch_mu);
    atomic_store_explicit(&G.force_resync, true, memory_order_relaxed);
    pthread_cond_signal(&G.watch_cv);
    pthread_mutex_unlock(&G.watch_mu);
}

static void *fs_events_worker(void *arg) {
    (void)arg;
    const char *home = getenv("HOME");
    if (!home) home = "/Users/admin";
    char ss_sup[DJ_STR_PATH], music_dir[DJ_STR_PATH], dl_dir[DJ_STR_PATH];
    snprintf(ss_sup, sizeof(ss_sup), "%s/Library/Application Support/SoFTTSeek", home);
    snprintf(music_dir, sizeof(music_dir), "%s/Music", home);
    snprintf(dl_dir, sizeof(dl_dir), "%s/Downloads", home);

    const char *candidates[6] = {
        G.softtseek_root_dir, G.softtseek_dir, ss_sup, music_dir, dl_dir, NULL
    };
    CFMutableArrayRef paths = CFArrayCreateMutable(kCFAllocatorDefault, 8, &kCFTypeArrayCallBacks);
    struct stat st;
    for (int i = 0; candidates[i]; i++) {
        if (candidates[i][0] && stat(candidates[i], &st) == 0 && S_ISDIR(st.st_mode)) {
            CFStringRef s = CFStringCreateWithCString(kCFAllocatorDefault, candidates[i], kCFStringEncodingUTF8);
            if (s) { CFArrayAppendValue(paths, s); CFRelease(s); }
        }
    }
    if (CFArrayGetCount(paths) > 0) {
        FSEventStreamContext ctx = {0, NULL, NULL, NULL, NULL};
        FSEventStreamRef stream = FSEventStreamCreate(
            kCFAllocatorDefault,
            fs_events_callback,
            &ctx,
            paths,
            kFSEventStreamEventIdSinceNow,
            0.05, /* 50ms instant SoFTTSeek sync! */
            kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagNoDefer
        );
        if (stream) {
            G.fs_runloop = CFRunLoopGetCurrent();
            FSEventStreamScheduleWithRunLoop(stream, G.fs_runloop, kCFRunLoopDefaultMode);
            FSEventStreamStart(stream);
            CFRunLoopRun();
            FSEventStreamStop(stream);
            FSEventStreamInvalidate(stream);
            FSEventStreamRelease(stream);
            G.fs_runloop = NULL;
        }
    }
    CFRelease(paths);
    return NULL;
}

static void *scan_library_worker(void *arg) {
    (void)arg;
    sync_library_once(true);
    pthread_mutex_lock(&G.data_mu);
    G.lib_scanning = false;
    pthread_mutex_unlock(&G.data_mu);
    return NULL;
}

static void *library_watcher_worker(void *arg) {
    (void)arg;
    int cycle = 0;
    while (atomic_load(&G.watcher_run)) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 2; /* 2s fallback heartbeat; FSEvents wakes instantly in <50ms! */
        pthread_mutex_lock(&G.watch_mu);
        while (atomic_load(&G.watcher_run) && !atomic_load(&G.force_resync)) {
            int rc = pthread_cond_timedwait(&G.watch_cv, &G.watch_mu, &ts);
            if (rc == ETIMEDOUT) break;
        }
        bool forced = atomic_exchange(&G.force_resync, false);
        pthread_mutex_unlock(&G.watch_mu);

        if (!atomic_load(&G.watcher_run)) break;
        cycle++;
        sync_library_once(forced || (cycle % 10) == 0);
    }
    return NULL;
}

/* -------------------- MyInstants Search, Preview & Pad Loader -------------------- */
typedef struct {
    int32_t pad_index;
    char name[DJ_STR_SHORT];
    char url[DJ_STR_PATH];
} PadLoadJob;

static void *pad_load_worker(void *arg) {
    PadLoadJob *job = (PadLoadJob *)arg;
    int pi = job->pad_index;
    char sb_dir[DJ_STR_PATH];
    snprintf(sb_dir, sizeof(sb_dir), "%s/sounds", G.cache_dir);
    ensure_dir(sb_dir);

    uint32_t h = 2166136261u;
    for (size_t i = 0; job->url[i]; i++) { h ^= (uint8_t)job->url[i]; h *= 16777619u; }
    char local_mp3[DJ_STR_PATH];
    snprintf(local_mp3, sizeof(local_mp3), "%s/mi_%08x.mp3", sb_dir, h);

    struct stat st;
    if (stat(local_mp3, &st) != 0 || st.st_size < 1024) {
        char esc_u[DJ_STR_PATH * 2], esc_o[DJ_STR_PATH * 2];
        shell_escape(job->url, esc_u, sizeof(esc_u));
        shell_escape(local_mp3, esc_o, sizeof(esc_o));
        char cmd[DJ_STR_PATH * 4];
        snprintf(cmd, sizeof(cmd),
                 "curl -fsSL -m 10 -A 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7)' %s -o %s >/dev/null 2>&1",
                 esc_u, esc_o);
        int rc = system(cmd);
        (void)rc;
    }

    uint64_t frames = 0;
    float *pcm = decode_file_ffmpeg(local_mp3, &frames);
    if (pi < 0) {
        if (pcm && frames > 100) {
            pthread_mutex_lock(&G.audio_mu);
            /* Immediately deactivate prior preview voices BEFORE freeing old PCM (eliminates UAF!) */
            for (int vi = 0; vi < DJ_MAX_VOICES; vi++) {
                if (G.voices[vi].active && G.voices[vi].pad_index == -1) {
                    G.voices[vi].active = false;
                    G.voices[vi].fading_out = false;
                    G.voices[vi].counted = false;
                }
            }
            G.preview_active_voices = 0;
            float *old = G.preview_pcm;
            G.preview_pcm = pcm;
            G.preview_frames = frames;
            int slot = alloc_voice_slot();
            G.voices[slot].active = true;
            G.voices[slot].fading_out = false;
            G.voices[slot].counted = true;
            G.voices[slot].fade_gain = 1.0f;
            G.voices[slot].pad_index = -1;
            G.voices[slot].pos = 0.0;
            G.voices[slot].pcm = pcm;
            G.voices[slot].frames = frames;
            G.voices[slot].start_seq = ++G.voice_seq;
            G.preview_active_voices = 1;
            sync_sb_atomics();
            pthread_mutex_unlock(&G.audio_mu);
            free(old);
        } else {
            pthread_mutex_lock(&G.data_mu);
            str_copy(G.mi_status, sizeof(G.mi_status), "Preview download failed");
            pthread_mutex_unlock(&G.data_mu);
        }
        free(job);
        return NULL;
    }

    if (pcm && frames > 100) {
        pthread_mutex_lock(&G.audio_mu);
        for (int vi = 0; vi < DJ_MAX_VOICES; vi++) {
            if (G.voices[vi].active && G.voices[vi].pad_index == pi) {
                G.voices[vi].active = false;
                G.voices[vi].counted = false;
            }
        }
        float *old = G.pads[pi].pcm;
        G.pads[pi].pcm = pcm;
        G.pads[pi].frames = frames;
        G.pads[pi].active_voices = 0;
        G.pads[pi].loading = false;
        str_copy(G.pads[pi].name, sizeof(G.pads[pi].name), job->name);
        str_copy(G.pads[pi].url, sizeof(G.pads[pi].url), job->url);
        sync_sb_atomics();
        pthread_mutex_unlock(&G.audio_mu);
        free(old);
    } else {
        pthread_mutex_lock(&G.audio_mu);
        G.pads[pi].loading = false;
        sync_sb_atomics();
        pthread_mutex_unlock(&G.audio_mu);
    }
    free(job);
    return NULL;
}

static void launch_pad_download(int32_t pi, const char *name, const char *url) {
    if (pi >= 0 && pi < DJ_MAX_PADS) {
        pthread_mutex_lock(&G.audio_mu);
        G.pads[pi].loading = true;
        str_copy(G.pads[pi].name, sizeof(G.pads[pi].name), name);
        str_copy(G.pads[pi].url, sizeof(G.pads[pi].url), url);
        sync_sb_atomics();
        pthread_mutex_unlock(&G.audio_mu);
    }
    PadLoadJob *job = (PadLoadJob *)calloc(1, sizeof(PadLoadJob));
    job->pad_index = pi;
    str_copy(job->name, sizeof(job->name), name);
    str_copy(job->url, sizeof(job->url), url);
    pthread_t th;
    pthread_create(&th, NULL, pad_load_worker, job);
    pthread_detach(th);
}

static void *myinstants_search_worker(void *arg) {
    char *query = (char *)arg;
    char esc_q[256];
    shell_escape(query, esc_q, sizeof(esc_q));
    char cmd[1024];
    snprintf(cmd, sizeof(cmd),
             "python3 -c \""
             "import urllib.request, urllib.parse, re, html, sys; "
             "q = urllib.parse.quote(sys.argv[1]); "
             "req = urllib.request.Request('https://www.myinstants.com/en/search/?name=' + q, "
             "headers={'User-Agent':'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7)'}); "
             "s = urllib.request.urlopen(req, timeout=10).read().decode('utf-8','ignore'); "
             "ms = re.findall(r\\\"play\\('(/media/sounds/[^']+\\.mp3)'.*?>([^<]+)</a>\\\", s, re.S); "
             "[print(html.unescape(n).strip().replace('\\t',' ').replace('\\n',' ') + '\\thttps://www.myinstants.com' + u) for u,n in ms[:16]]"
             "\" %s 2>/dev/null", esc_q);
    FILE *fp = popen(cmd, "r");
    MiEntry tmp[DJ_MAX_MI_RESULTS];
    int cnt = 0;
    if (fp) {
        char line[768];
        while (cnt < DJ_MAX_MI_RESULTS && fgets(line, sizeof(line), fp)) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            char *tab = strchr(line, '\t');
            if (!tab) continue;
            *tab = '\0';
            str_copy(tmp[cnt].name, sizeof(tmp[cnt].name), line);
            str_copy(tmp[cnt].mp3_url, sizeof(tmp[cnt].mp3_url), tab + 1);
            cnt++;
        }
        pclose(fp);
    }

    pthread_mutex_lock(&G.data_mu);
    memcpy(G.mi_results, tmp, (size_t)cnt * sizeof(MiEntry));
    G.mi_count = cnt;
    G.mi_searching = false;
    snprintf(G.mi_status, sizeof(G.mi_status), cnt > 0 ? "Found %d MyInstants sounds" : "No sounds found", cnt);
    pthread_mutex_unlock(&G.data_mu);

    free(query);
    return NULL;
}

typedef struct {
    char *query;
    uint64_t gen;
} YtSearchReq;

static void *youtube_search_worker(void *arg) {
    YtSearchReq *req_in = (YtSearchReq *)arg;
    char *query = req_in->query;
    uint64_t my_gen = req_in->gen;
    free(req_in);

    /* Fast in-memory cache hit (~0ms) when user edits/re-types matching query */
    pthread_mutex_lock(&G.data_mu);
    for (int i = 0; i < DJ_YT_CACHE_CAP; i++) {
        if (G.yt_cache[i].count > 0 && strcasecmp(G.yt_cache[i].query, query) == 0) {
            if (atomic_load(&G.yt_search_gen) == my_gen) {
                memcpy(G.yt_results, G.yt_cache[i].items, (size_t)G.yt_cache[i].count * sizeof(YtEntry));
                G.yt_count = G.yt_cache[i].count;
                G.yt_searching = false;
                atomic_store_explicit(&G.yt_ready, G.yt_dlp_path[0] ? 1 : 0, memory_order_relaxed);
                snprintf(G.yt_status, sizeof(G.yt_status), "Found %d YouTube tracks", G.yt_cache[i].count);
                atomic_fetch_add(&G.a_yt_res_gen, 1);
            }
            pthread_mutex_unlock(&G.data_mu);
            free(query);
            return NULL;
        }
    }
    pthread_mutex_unlock(&G.data_mu);

    char esc_q[512];
    shell_escape(query, esc_q, sizeof(esc_q));

    /* Compressed IPv4-first InnerTube JSON API (~87KB gzip vs 1.6MB HTML!) + oEmbed for direct URLs */
    char cmd[4096];
    snprintf(cmd, sizeof(cmd),
             "python3 -c \""
             "import subprocess, urllib.parse, re, json, sys\n"
             "q = sys.argv[1].strip()\n"
             "if not q: sys.exit(0)\n"
             "m_url = re.search(r'(?:v=|youtu\\\\.be/|shorts/|live/)([A-Za-z0-9_-]{11})', q)\n"
             "if m_url:\n"
             "  vid = m_url.group(1)\n"
             "  watch = f'https://www.youtube.com/watch?v={vid}'\n"
             "  title, chan = f'YouTube Track ({vid})', 'YouTube'\n"
             "  try:\n"
             "    raw = subprocess.check_output(['/usr/bin/curl','-4','--compressed','-fsSL','--max-time','4','https://www.youtube.com/oembed?format=json&url='+urllib.parse.quote(watch)], stderr=subprocess.DEVNULL)\n"
             "    meta = json.loads(raw)\n"
             "    title = (meta.get('title') or title).replace('\\\\t',' ').replace('\\\\n',' ')\n"
             "    chan = (meta.get('author_name') or chan).replace('\\\\t',' ').replace('\\\\n',' ')\n"
             "  except Exception: pass\n"
             "  print(f'{vid}\\\\t{title}\\\\t{chan}\\\\t180\\\\t{watch}')\n"
             "  sys.exit(0)\n"
             "payload = json.dumps({'context':{'client':{'clientName':'WEB','clientVersion':'2.20241201.01.00'}},'query':q})\n"
             "raw = subprocess.check_output(['/usr/bin/curl','-4','--compressed','-fsSL','--max-time','5','-H','Content-Type: application/json','-d',payload,'https://www.youtube.com/youtubei/v1/search'], stderr=subprocess.DEVNULL)\n"
             "data = json.loads(raw)\n"
             "def walk(o):\n"
             "  if isinstance(o, dict):\n"
             "    if 'videoRenderer' in o: yield o['videoRenderer']\n"
             "    for v in o.values(): yield from walk(v)\n"
             "  elif isinstance(o, list):\n"
             "    for v in o: yield from walk(v)\n"
             "def parse_dur(s):\n"
             "  parts = [int(x) for x in s.split(':') if x.isdigit()]\n"
             "  t = 0\n"
             "  for p in parts: t = t * 60 + p\n"
             "  return t\n"
             "seen = set()\n"
             "for vr in walk(data):\n"
             "  vid = vr.get('videoId','')\n"
             "  if not vid or vid in seen: continue\n"
             "  seen.add(vid)\n"
             "  title = ''.join(r.get('text','') for r in vr.get('title',{}).get('runs',[])).replace('\\\\t',' ').replace('\\\\n',' ')\n"
             "  chan = ''.join(r.get('text','') for r in vr.get('ownerText',{}).get('runs',[])).replace('\\\\t',' ').replace('\\\\n',' ') or 'YouTube'\n"
             "  dur = parse_dur(vr.get('lengthText',{}).get('simpleText','0:00'))\n"
             "  print(f'{vid}\\\\t{title}\\\\t{chan}\\\\t{dur}\\\\thttps://www.youtube.com/watch?v={vid}')\n"
             "  if len(seen) >= 14: break\n"
             "\" %s 2>/dev/null",
             esc_q);

    FILE *fp = popen(cmd, "r");
    YtEntry tmp[DJ_MAX_YT_RESULTS];
    int cnt = 0;
    if (fp) {
        char line[1024];
        while (cnt < DJ_MAX_YT_RESULTS && fgets(line, sizeof(line), fp)) {
            if (atomic_load(&G.yt_search_gen) != my_gen) break;
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            char *p1 = strchr(line, '\t'); if (!p1) continue; *p1++ = '\0';
            char *p2 = strchr(p1, '\t');   if (!p2) continue; *p2++ = '\0';
            char *p3 = strchr(p2, '\t');   if (!p3) continue; *p3++ = '\0';
            char *p4 = strchr(p3, '\t');   if (!p4) continue; *p4++ = '\0';
            str_copy(tmp[cnt].id, sizeof(tmp[cnt].id), line);
            str_copy(tmp[cnt].title, sizeof(tmp[cnt].title), p1);
            str_copy(tmp[cnt].channel, sizeof(tmp[cnt].channel), p2);
            tmp[cnt].duration_sec = (float)atof(p3);
            str_copy(tmp[cnt].url, sizeof(tmp[cnt].url), p4);
            cnt++;
        }
        pclose(fp);
    }

    pthread_mutex_lock(&G.data_mu);
    if (cnt > 0) {
        int slot = G.yt_cache_next % DJ_YT_CACHE_CAP;
        G.yt_cache_next++;
        str_copy(G.yt_cache[slot].query, sizeof(G.yt_cache[slot].query), query);
        memcpy(G.yt_cache[slot].items, tmp, (size_t)cnt * sizeof(YtEntry));
        G.yt_cache[slot].count = cnt;
    }
    /* Latest-wins guard: stale keystrokes NEVER overwrite newer typed searches! */
    if (atomic_load(&G.yt_search_gen) == my_gen) {
        memcpy(G.yt_results, tmp, (size_t)cnt * sizeof(YtEntry));
        G.yt_count = cnt;
        G.yt_searching = false;
        if (cnt > 0) {
            atomic_store_explicit(&G.yt_ready, G.yt_dlp_path[0] ? 1 : 0, memory_order_relaxed);
            snprintf(G.yt_status, sizeof(G.yt_status), "Found %d YouTube tracks", cnt);
        } else {
            str_copy(G.yt_status, sizeof(G.yt_status), "No YouTube results (check connection)");
        }
        atomic_fetch_add(&G.a_yt_res_gen, 1);
    }
    pthread_mutex_unlock(&G.data_mu);

    free(query);
    return NULL;
}

static void match_spotify_local_paths(SpotifyEntry *items, int cnt) {
    for (int i = 0; i < cnt; i++) {
        if (items[i].local_path[0] && access(items[i].local_path, R_OK) == 0) continue;
        items[i].local_path[0] = '\0';
        for (int li = 0; li < G.lib_count; li++) {
            if (strcasestr(G.lib[li].title, items[i].title) &&
                (!items[i].artist[0] || strcasestr(G.lib[li].artist, items[i].artist) ||
                 strcasestr(G.lib[li].title, items[i].artist))) {
                str_copy(items[i].local_path, sizeof(items[i].local_path), G.lib[li].path);
                break;
            }
        }
    }
}

static void *spotify_sync_worker(void *arg) {
    char *url_arg = (char *)arg;
    const char *home = getenv("HOME");
    if (!home) home = "/Users/admin";
    char url_file[DJ_STR_PATH];
    snprintf(url_file, sizeof(url_file), "%s/spotify_url.txt", G.cache_dir);

    char sync_url[DJ_STR_PATH] = "";
    if (url_arg && url_arg[0]) {
        str_copy(sync_url, sizeof(sync_url), url_arg);
        FILE *wf = fopen(url_file, "w");
        if (wf) { fprintf(wf, "%s\n", sync_url); fclose(wf); }
    } else {
        FILE *rf = fopen(url_file, "r");
        if (rf) {
            if (fgets(sync_url, sizeof(sync_url), rf)) {
                size_t l = strlen(sync_url);
                while (l > 0 && (sync_url[l - 1] == '\n' || sync_url[l - 1] == '\r')) sync_url[--l] = '\0';
            }
            fclose(rf);
        }
    }

    char esc_u[DJ_STR_PATH * 2];
    shell_escape(sync_url, esc_u, sizeof(esc_u));

    char cmd[4096];
    snprintf(cmd, sizeof(cmd),
             "python3 -c \""
             "import sqlite3, subprocess, re, json, os, sys\n"
             "url_in = sys.argv[1].strip()\n"
             "sp = os.path.expanduser('~/Library/Application Support/SoFTTSeek/softtseek.db')\n"
             "rows = []\n"
             "pname = 'SoFTTSeek Spotify'\n"
             "seen = set()\n"
             "if os.path.exists(sp):\n"
             "  try:\n"
             "    c = sqlite3.connect('file:' + sp + '?mode=ro', uri=True)\n"
             "    if not url_in:\n"
             "      r0 = c.execute('SELECT playlist_url, playlist_name FROM spotify_sync_settings WHERE enabled=1 ORDER BY id DESC LIMIT 1').fetchone()\n"
             "      if r0 and r0[0]:\n"
             "        url_in = r0[0]\n"
             "        if r0[1]: pname = r0[1]\n"
             "    for r in c.execute('SELECT artist, title, album, COALESCE(duration_ms,0), COALESCE(local_path,\\'\\'), COALESCE(spotify_track_id,\\'\\'), COALESCE(playlist_name,\\'\\') FROM spotify_sync_songs ORDER BY id DESC LIMIT 250'):\n"
             "      art, tit, alb, dms, lp, tid, pn = r\n"
             "      if not tit: continue\n"
             "      if pn and pname == 'SoFTTSeek Spotify': pname = pn\n"
             "      key = (tit.lower(), (art or '').lower())\n"
             "      if key in seen: continue\n"
             "      seen.add(key)\n"
             "      uri = f'spotify:track:{tid}' if tid else ''\n"
             "      rows.append((tit, art or 'Spotify', alb or '', round(dms/1000.0,1), lp or '', uri))\n"
             "  except Exception: pass\n"
             "if url_in:\n"
             "  m = re.search(r'(playlist|album|track)[/:]([A-Za-z0-9]+)', url_in)\n"
             "  if m:\n"
             "    kind, sid = m.group(1), m.group(2)\n"
             "    eu = f'https://open.spotify.com/embed/{kind}/{sid}'\n"
             "    try:\n"
             "      html = subprocess.check_output(['/usr/bin/curl','-4','--compressed','-fsSL','--max-time','7','-A','Mozilla/5.0',eu], stderr=subprocess.DEVNULL).decode('utf-8','ignore')\n"
             "      mn = re.search(r'<script id=\\\"__NEXT_DATA__\\\"[^>]*>(.*?)</script>', html, re.S)\n"
             "      if mn:\n"
             "        ent = json.loads(mn.group(1)).get('props',{}).get('pageProps',{}).get('state',{}).get('data',{}).get('entity',{})\n"
             "        if ent.get('name'): pname = ent['name']\n"
             "        tl = ent.get('trackList', [])\n"
             "        if not tl and ent.get('type') == 'track':\n"
             "          arts = ', '.join(a.get('name','') for a in ent.get('artists',[]) if a.get('name'))\n"
             "          tl = [{'title': ent.get('name',''), 'subtitle': arts, 'duration': ent.get('duration',0), 'uri': ent.get('uri','')}]\n"
             "        for t in tl:\n"
             "          tit = (t.get('title') or '').replace('\\\\t',' ').strip()\n"
             "          art = (t.get('subtitle') or 'Spotify').replace('\\\\xa0',' ').replace('\\\\t',' ').strip()\n"
             "          dur = round((t.get('duration') or 0)/1000.0, 1)\n"
             "          uri = (t.get('uri') or '').replace('\\\\t',' ')\n"
             "          if not tit: continue\n"
             "          key = (tit.lower(), art.lower())\n"
             "          if key in seen: continue\n"
             "          seen.add(key)\n"
             "          rows.append((tit, art, pname, dur, '', uri))\n"
             "    except Exception: pass\n"
             "print('PLAYLIST\\t' + pname.replace('\\\\t',' '))\n"
             "for tit, art, alb, dur, lp, uri in rows[:256]:\n"
             "  print(f'{tit}\\\\t{art}\\\\t{alb}\\\\t{dur}\\\\t{lp}\\\\t{uri}')\n"
             "\" %s 2>/dev/null",
             esc_u);

    SpotifyEntry tmp[DJ_MAX_SPOTIFY];
    int cnt = 0;
    char pname[DJ_STR_SHORT] = "Spotify Sync";
    FILE *fp = popen(cmd, "r");
    if (fp) {
        char line[2048];
        while (fgets(line, sizeof(line), fp)) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            if (strncmp(line, "PLAYLIST\t", 9) == 0) {
                if (line[9]) str_copy(pname, sizeof(pname), line + 9);
                continue;
            }
            if (cnt >= DJ_MAX_SPOTIFY) continue;
            char *p1 = strchr(line, '\t'); if (!p1) continue; *p1++ = '\0';
            char *p2 = strchr(p1, '\t');   if (!p2) continue; *p2++ = '\0';
            char *p3 = strchr(p2, '\t');   if (!p3) continue; *p3++ = '\0';
            char *p4 = strchr(p3, '\t');   if (!p4) continue; *p4++ = '\0';
            char *p5 = strchr(p4, '\t');   if (!p5) continue; *p5++ = '\0';
            memset(&tmp[cnt], 0, sizeof(tmp[cnt]));
            str_copy(tmp[cnt].title, sizeof(tmp[cnt].title), line);
            str_copy(tmp[cnt].artist, sizeof(tmp[cnt].artist), p1);
            str_copy(tmp[cnt].album, sizeof(tmp[cnt].album), p2);
            tmp[cnt].duration_sec = (float)atof(p3);
            if (tmp[cnt].duration_sec <= 1.0f) tmp[cnt].duration_sec = 180.0f;
            str_copy(tmp[cnt].local_path, sizeof(tmp[cnt].local_path), p4);
            str_copy(tmp[cnt].uri, sizeof(tmp[cnt].uri), p5);
            cnt++;
        }
        pclose(fp);
    }

    pthread_mutex_lock(&G.data_mu);
    match_spotify_local_paths(tmp, cnt);
    memcpy(G.spotify_tracks, tmp, (size_t)cnt * sizeof(SpotifyEntry));
    G.spotify_count = cnt;
    G.spotify_syncing = false;
    str_copy(G.spotify_playlist, sizeof(G.spotify_playlist), pname);
    if (sync_url[0]) str_copy(G.spotify_url, sizeof(G.spotify_url), sync_url);
    if (cnt > 0) {
        snprintf(G.spotify_status, sizeof(G.spotify_status), "%s · %d tracks synced", pname, cnt);
    } else {
        str_copy(G.spotify_status, sizeof(G.spotify_status),
                 sync_url[0] ? "Could not read public Spotify playlist URL" : "Paste a Spotify playlist/album/track URL or sync in SoFTTSeek");
    }
    atomic_fetch_add(&G.spotify_gen, 1);
    pthread_mutex_unlock(&G.data_mu);

    free(url_arg);
    return NULL;
}

static void find_exec_bin(const char *cands[], char *dst, size_t cap, const char *fallback) {
    for (int i = 0; cands[i]; i++) {
        if (access(cands[i], X_OK) == 0) {
            str_copy(dst, cap, cands[i]);
            return;
        }
    }
    str_copy(dst, cap, fallback ? fallback : "");
}

/* -------------------- Public C FFI API for Blood -------------------- */
int32_t dj_init(void) {
    if (G_inited) return 1;
    memset(&G, 0, sizeof(G));

    pthread_mutexattr_t mattr;
    pthread_mutexattr_init(&mattr);
    pthread_mutexattr_setprotocol(&mattr, PTHREAD_PRIO_INHERIT);
    pthread_mutex_init(&G.audio_mu, &mattr);
    pthread_mutexattr_destroy(&mattr);

    pthread_mutex_init(&G.ui_mu, NULL);
    pthread_mutex_init(&G.data_mu, NULL);
    pthread_mutex_init(&G.watch_mu, NULL);
    pthread_cond_init(&G.watch_cv, NULL);

    const char *home = getenv("HOME");
    if (!home) home = "/Users/admin";

    /* Ensure Homebrew/local tools are resolvable when launched from /Applications/Sanguine.app (Finder sets minimal PATH) */
    const char *cur_path = getenv("PATH");
    char new_path[2048];
    snprintf(new_path, sizeof(new_path),
             "/opt/homebrew/bin:/usr/local/bin:%s/.local/bin:%s",
             home, (cur_path && cur_path[0]) ? cur_path : "/usr/bin:/bin:/usr/sbin:/sbin");
    setenv("PATH", new_path, 1);

    snprintf(G.cache_dir, sizeof(G.cache_dir), "%s/.cache/blood-dj", home);
    ensure_dir(G.cache_dir);

    char bundled_yt[DJ_STR_PATH] = "";
    char exe_buf[DJ_STR_PATH] = "";
    uint32_t exe_sz = sizeof(exe_buf);
    if (_NSGetExecutablePath(exe_buf, &exe_sz) == 0) {
        char real_exe[DJ_STR_PATH];
        if (realpath(exe_buf, real_exe)) str_copy(exe_buf, sizeof(exe_buf), real_exe);
        char *slash = strrchr(exe_buf, '/');
        if (slash) {
            *slash = '\0';
            snprintf(bundled_yt, sizeof(bundled_yt), "%s/../Helpers/yt-dlp", exe_buf);
        }
    }
    char local_yt[DJ_STR_PATH];
    snprintf(local_yt, sizeof(local_yt), "%s/.local/bin/yt-dlp", home);
    const char *yt_cands[] = {
        bundled_yt[0] ? bundled_yt : "/nonexistent",
        "/opt/homebrew/bin/yt-dlp",
        "/usr/local/bin/yt-dlp",
        local_yt,
        NULL
    };
    find_exec_bin(yt_cands, G.yt_dlp_path, sizeof(G.yt_dlp_path), "yt-dlp");

    const char *node_cands[] = { "/opt/homebrew/bin/node", "/usr/local/bin/node", NULL };
    find_exec_bin(node_cands, G.node_path, sizeof(G.node_path), "");

    const char *ff_cands[] = { "/opt/homebrew/bin/ffmpeg", "/usr/local/bin/ffmpeg", NULL };
    find_exec_bin(ff_cands, G.ffmpeg_path, sizeof(G.ffmpeg_path), "");

    const char *curl_cands[] = { "/usr/bin/curl", "/opt/homebrew/bin/curl", NULL };
    find_exec_bin(curl_cands, G.curl_path, sizeof(G.curl_path), "curl");

    atomic_store_explicit(&G.yt_ready, (access(G.yt_dlp_path, X_OK) == 0) ? 1 : 0, memory_order_relaxed);
    atomic_store_explicit(&G.softtseek_status, check_softtseek_live_status(home), memory_order_relaxed);

    G.crossfader = 0.0f;
    G.xf_cur = 0.0f;
    G.xf_curve = 0;
    atomic_store_explicit(&G.a_xf_curve, 0, memory_order_relaxed);
    G.master_vol = 0.90f;
    G.master_cur = 0.90f;
    G.master_lim_gain = 1.0f;
    G.sb_master_vol = 0.90f;
    G.sb_master_cur = 0.90f;
    G.sb_polyphonic = true;
    atomic_store_explicit(&G.a_sb_poly, true, memory_order_relaxed);

    for (int di = 0; di < 2; di++) {
        G.decks[di].gain = 1.0f; /* unity at top tick! */
        G.decks[di].gain_cur = 1.0f;
        G.decks[di].eq_low = 1.0f;
        G.decks[di].eq_mid = 1.0f;
        G.decks[di].eq_high = 1.0f;
        G.decks[di].filter_val = 0.0f;
        G.decks[di].loop_beats = 4;
        G.decks[di].quantize_snap = true;
        G.decks[di].key_lock = true;
        for (int c = 0; c < DJ_MAX_CUES; c++) G.decks[di].hot_cues[c] = -1.0;
        iso3_init(&G.decks[di].iso);
        str_copy(G.decks[di].load_status, sizeof(G.decks[di].load_status), "Drag a track here");
        sync_deck_atomics(&G.decks[di]);
    }

    static const char *init_names[8] = {
        "Funk Flex Bomb", "DJ Airhorn", "Police Siren", "Nuclear Alarm",
        "DJ Rewind", "Vinyl Scratch", "Vine Boom", "Imperial Alert"
    };
    static const char *init_urls[8] = {
        "https://www.myinstants.com/media/sounds/funkmaster-flex-bomb-sound-effect-from-youtube-by-offliberty.mp3",
        "https://www.myinstants.com/media/sounds/dj-airhorn-sound-effect-kingbeatz_1.mp3",
        "https://www.myinstants.com/media/sounds/11900601.mp3",
        "https://www.myinstants.com/media/sounds/nuclear-alarm-siren.mp3",
        "https://www.myinstants.com/media/sounds/dj-rewind-sound-effect_pFu6JLv.mp3",
        "https://www.myinstants.com/media/sounds/record-scratch-clean.mp3",
        "https://www.myinstants.com/media/sounds/vine-boom.mp3",
        "https://www.myinstants.com/media/sounds/imperial-alert.mp3"
    };

    for (int i = 0; i < DJ_MAX_PADS; i++) {
        G.pads[i].volume = 0.90f;
        G.pads[i].vol_cur = 0.90f;
        str_copy(G.pads[i].name, sizeof(G.pads[i].name), init_names[i]);
        str_copy(G.pads[i].url, sizeof(G.pads[i].url), init_urls[i]);
        G.pads[i].pcm = synth_fallback_pad(i, &G.pads[i].frames);
        launch_pad_download(i, init_names[i], init_urls[i]);
    }
    sync_sb_atomics();

    start_coreaudio();

    detect_softtseek_dir();
    G.lib_scanning = true;
    atomic_store(&G.lib_gen, 1);
    pthread_t th_scan;
    pthread_create(&th_scan, NULL, scan_library_worker, NULL);
    pthread_detach(th_scan);

    atomic_store(&G.watcher_run, true);
    pthread_create(&G.watcher_thread, NULL, library_watcher_worker, NULL);
    pthread_create(&G.fs_thread, NULL, fs_events_worker, NULL);

    G.mi_searching = true;
    str_copy(G.mi_status, sizeof(G.mi_status), "Loading MyInstants FX...");
    pthread_t th_mi;
    pthread_create(&th_mi, NULL, myinstants_search_worker, strdup("funk flex bomb"));
    pthread_detach(th_mi);

    G.yt_searching = false;
    G.yt_count = 0;
    str_copy(G.yt_status, sizeof(G.yt_status), "Type to search YouTube or paste URL");

    G.spotify_syncing = true;
    str_copy(G.spotify_status, sizeof(G.spotify_status), "Checking Spotify / SoFTTSeek sync...");
    pthread_t th_sp;
    pthread_create(&th_sp, NULL, spotify_sync_worker, NULL);
    pthread_detach(th_sp);

    G_inited = true;
    return G.audio_running ? 1 : 0;
}

void dj_apply_app_icon(void) {
    char icon_path[DJ_STR_PATH] = "";
    char exe_path[DJ_STR_PATH] = "";
    uint32_t sz = sizeof(exe_path);
    if (_NSGetExecutablePath(exe_path, &sz) == 0) {
        char real[DJ_STR_PATH];
        if (realpath(exe_path, real)) str_copy(exe_path, sizeof(exe_path), real);
        char *slash = strrchr(exe_path, '/');
        if (slash) {
            *slash = '\0';
            snprintf(icon_path, sizeof(icon_path), "%s/../Resources/AppIcon.icns", exe_path);
        }
    }
    if (!icon_path[0] || access(icon_path, R_OK) != 0) {
        if (access("assets/AppIcon.icns", R_OK) == 0) str_copy(icon_path, sizeof(icon_path), "assets/AppIcon.icns");
        else if (access("/Applications/Sanguine.app/Contents/Resources/AppIcon.icns", R_OK) == 0) {
            str_copy(icon_path, sizeof(icon_path), "/Applications/Sanguine.app/Contents/Resources/AppIcon.icns");
        }
    }
    if (!icon_path[0] || access(icon_path, R_OK) != 0) return;

    Class cls_app = objc_getClass("NSApplication");
    Class cls_str = objc_getClass("NSString");
    Class cls_img = objc_getClass("NSImage");
    if (!cls_app || !cls_str || !cls_img) return;

    id app = ((id (*)(id, SEL))objc_msgSend)((id)cls_app, sel_registerName("sharedApplication"));
    if (!app) return;
    id ns_path = ((id (*)(id, SEL, const char *))objc_msgSend)((id)cls_str, sel_registerName("stringWithUTF8String:"), icon_path);
    if (!ns_path) return;
    id img_alloc = ((id (*)(id, SEL))objc_msgSend)((id)cls_img, sel_registerName("alloc"));
    id img = ((id (*)(id, SEL, id))objc_msgSend)(img_alloc, sel_registerName("initWithContentsOfFile:"), ns_path);
    if (img) {
        ((void (*)(id, SEL, id))objc_msgSend)(app, sel_registerName("setApplicationIconImage:"), img);
    }
}

void dj_shutdown(void) {
    if (!G_inited) return;
    if (atomic_load(&G.watcher_run)) {
        atomic_store(&G.watcher_run, false);
        pthread_mutex_lock(&G.watch_mu);
        pthread_cond_broadcast(&G.watch_cv);
        pthread_mutex_unlock(&G.watch_mu);
        if (G.fs_runloop) CFRunLoopStop(G.fs_runloop);
        pthread_join(G.fs_thread, NULL);
        pthread_join(G.watcher_thread, NULL);
    }
    if (atomic_load(&G.recording)) {
        atomic_store(&G.recording, false);
        atomic_store(&G.rec_thread_run, false);
        pthread_join(G.rec_thread, NULL);
    }
    if (G.audio_running) {
        AudioOutputUnitStop(G.output_unit);
        AudioUnitUninitialize(G.output_unit);
        AudioComponentInstanceDispose(G.output_unit);
        G.audio_running = false;
    }
    G_inited = false;
}

/* -------------------- Deck Controls -------------------- */
void dj_deck_load_file(int32_t deck, const char *path, const char *title, const char *artist, const char *genre) {
    if (deck < 0 || deck > 1 || !path || !path[0]) return;
    pthread_mutex_lock(&G.ui_mu);
    str_copy(G.decks[deck].load_status, sizeof(G.decks[deck].load_status), "Loading...");
    pthread_mutex_unlock(&G.ui_mu);
    pthread_mutex_lock(&G.audio_mu);
    G.decks[deck].loading = true;
    atomic_store_explicit(&G.decks[deck].a_loading, true, memory_order_relaxed);
    pthread_mutex_unlock(&G.audio_mu);

    LoadJob *job = (LoadJob *)calloc(1, sizeof(LoadJob));
    job->deck_idx = deck;
    str_copy(job->path, sizeof(job->path), path);
    if (title) str_copy(job->title, sizeof(job->title), title);
    if (artist) str_copy(job->artist, sizeof(job->artist), artist);
    if (genre) str_copy(job->genre, sizeof(job->genre), genre);
    job->is_youtube = false;
    pthread_t th;
    pthread_create(&th, NULL, deck_load_worker, job);
    pthread_detach(th);
}

void dj_deck_load_youtube(int32_t deck, const char *url, const char *yt_id, const char *title, const char *channel) {
    if (deck < 0 || deck > 1 || !url || !url[0]) return;
    pthread_mutex_lock(&G.ui_mu);
    str_copy(G.decks[deck].load_status, sizeof(G.decks[deck].load_status), "Fetching YouTube...");
    pthread_mutex_unlock(&G.ui_mu);
    pthread_mutex_lock(&G.audio_mu);
    G.decks[deck].loading = true;
    atomic_store_explicit(&G.decks[deck].a_loading, true, memory_order_relaxed);
    pthread_mutex_unlock(&G.audio_mu);

    LoadJob *job = (LoadJob *)calloc(1, sizeof(LoadJob));
    job->deck_idx = deck;
    str_copy(job->path, sizeof(job->path), url);
    if (yt_id) str_copy(job->yt_id, sizeof(job->yt_id), yt_id);
    if (title) str_copy(job->title, sizeof(job->title), title);
    if (channel) str_copy(job->artist, sizeof(job->artist), channel);
    str_copy(job->genre, sizeof(job->genre), "YouTube");
    job->is_youtube = true;
    pthread_t th;
    pthread_create(&th, NULL, deck_load_worker, job);
    pthread_detach(th);
}

void dj_deck_toggle_play(int32_t deck) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active && d->active->frames > 0) {
        d->scrub_active = false;
        if (d->pos >= (double)(d->active->frames - 10)) d->pos = d->cue_main;
        d->playing = !d->playing;
        d->scrub_vel = fmax(0.25, fmin(2.0, 1.0 + (double)d->pitch));
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

/* Return-to-Beginning / Cue: keeps playing seamlessly if already playing! */
void dj_deck_cue(int32_t deck) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active && d->active->frames > 0) {
        d->scrub_active = false;
        if (d->playing) {
            double target = (fabs(d->pos - d->cue_main) < 0.40 * (double)DJ_SAMPLE_RATE) ? 0.0 : d->cue_main;
            begin_deck_xfade(d, target);
            d->playing = true;
        } else {
            if (fabs(d->pos - d->cue_main) < 0.08 * (double)DJ_SAMPLE_RATE && d->pos > 0.08 * (double)DJ_SAMPLE_RATE) {
                d->pos = 0.0;
                d->cue_main = 0.0;
                d->scrub_target = 0.0;
            } else {
                double p = d->quantize_snap ? snap_to_nearest_transient(d->active, d->pos) : d->pos;
                d->pos = p;
                d->cue_main = p;
                d->scrub_target = p;
            }
        }
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_hot_cue(int32_t deck, int32_t slot, int32_t clear) {
    if (deck < 0 || deck > 1 || slot < 0 || slot >= DJ_MAX_CUES) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active) {
        if (clear) {
            d->hot_cues[slot] = -1.0;
        } else if (d->hot_cues[slot] < 0.0) {
            double p = d->quantize_snap ? snap_to_nearest_transient(d->active, d->pos) : d->pos;
            d->hot_cues[slot] = p;
        } else {
            d->scrub_active = false;
            begin_deck_xfade(d, d->hot_cues[slot]);
            if (!d->playing) {
                d->playing = true;
                d->scrub_vel = fmax(0.25, fmin(2.0, 1.0 + (double)d->pitch));
            }
        }
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_scrub_begin(int32_t deck) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active && d->active->frames > 4) {
        d->scrub_was_playing = d->playing;
        d->scrub_active = true;
        d->scrub_origin = d->pos;
        d->scrub_target = d->pos;
        d->scrub_vel = 0.0;
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_scrub_move(int32_t deck, float delta_sec) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active && d->active->frames > 4) {
        if (!d->scrub_active) {
            d->scrub_was_playing = d->playing;
            d->scrub_active = true;
            d->scrub_origin = d->pos;
            d->scrub_target = d->pos;
        }
        d->scrub_target += (double)delta_sec * (double)DJ_SAMPLE_RATE;
        if (d->scrub_target < 1.0) d->scrub_target = 1.0;
        if (d->scrub_target >= (double)(d->active->frames - 3)) d->scrub_target = (double)(d->active->frames - 3);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_scrub_offset(int32_t deck, float delta_sec) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active && d->active->frames > 4) {
        if (!d->scrub_active) {
            d->scrub_was_playing = d->playing;
            d->scrub_active = true;
            d->scrub_origin = d->pos;
        }
        double tf = d->scrub_origin + (double)delta_sec * (double)DJ_SAMPLE_RATE;
        if (tf < 1.0) tf = 1.0;
        if (tf >= (double)(d->active->frames - 3)) tf = (double)(d->active->frames - 3);
        d->scrub_target = tf;
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_scrub_to(int32_t deck, float target_sec) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active && d->active->frames > 4) {
        if (!d->scrub_active) {
            d->scrub_was_playing = d->playing;
            d->scrub_active = true;
            d->scrub_origin = d->pos;
        }
        double tf = (double)target_sec * (double)DJ_SAMPLE_RATE;
        if (tf < 1.0) tf = 1.0;
        if (tf >= (double)(d->active->frames - 3)) tf = (double)(d->active->frames - 3);
        d->scrub_target = tf;
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_scrub_end(int32_t deck) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->scrub_active) {
        d->scrub_active = false;
        d->playing = d->scrub_was_playing;
        if (!d->playing && d->quantize_snap && d->active) {
            double snapped = snap_to_nearest_transient(d->active, d->pos);
            d->pos = snapped;
            d->scrub_target = snapped;
            d->scrub_vel = 0.0;
            /* Let scrub_env decay smoothly in ~3ms instead of hard-zero pop */
        }
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_jump_transient(int32_t deck, int32_t dir) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active && d->active->transient_count > 0) {
        AudioTrackBuf *tb = d->active;
        double cur = d->pos;
        const double eps = 0.045 * (double)DJ_SAMPLE_RATE;
        if (dir >= 0) {
            for (int k = 0; k < tb->transient_count; k++) {
                if ((double)tb->transients[k] > cur + eps) {
                    begin_deck_xfade(d, (double)tb->transients[k]);
                    break;
                }
            }
        } else {
            for (int k = tb->transient_count - 1; k >= 0; k--) {
                if ((double)tb->transients[k] < cur - eps) {
                    begin_deck_xfade(d, (double)tb->transients[k]);
                    break;
                }
            }
        }
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_toggle_snap(int32_t deck) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    G.decks[deck].quantize_snap = !G.decks[deck].quantize_snap;
    sync_deck_atomics(&G.decks[deck]);
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_seek_norm(int32_t deck, float norm) {
    if (deck < 0 || deck > 1) return;
    if (norm < 0.0f) norm = 0.0f; if (norm > 0.999f) norm = 0.999f;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active && d->active->frames > 0) {
        double p = (double)norm * (double)d->active->frames;
        if (d->quantize_snap && !d->playing) p = snap_to_nearest_transient(d->active, p);
        begin_deck_xfade(d, p);
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_seek_delta_sec(int32_t deck, float delta_sec) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active && d->active->frames > 0) {
        begin_deck_xfade(d, d->pos + (double)delta_sec * (double)DJ_SAMPLE_RATE);
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_beatjump(int32_t deck, int32_t beats) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active && d->active->frames > 0) {
        double bpm = d->active->bpm > 40.0f ? (double)d->active->bpm : 120.0;
        double delta_f = (60.0 / bpm) * (double)beats * (double)DJ_SAMPLE_RATE;
        begin_deck_xfade(d, d->pos + delta_f);
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_nudge(int32_t deck, float amount) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    G.decks[deck].nudge = fmaxf(-0.25f, fminf(0.25f, amount));
    pthread_mutex_unlock(&G.audio_mu);
}

/* Continuous Master-Follow Sync: moving Deck 1's pitch automatically tracks a synced Deck 2! */
void dj_deck_set_pitch(int32_t deck, float pitch) {
    if (deck < 0 || deck > 1) return;
    int other = 1 - deck;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    Deck *o = &G.decks[other];
    d->pitch = fmaxf(-0.50f, fminf(0.50f, pitch));
    d->synced = false;
    if (o->synced && o->active && d->active && d->active->bpm > 40.0f && o->active->bpm > 40.0f) {
        float target_bpm = d->active->bpm * (1.0f + d->pitch);
        float obpm = o->active->bpm;
        if (target_bpm > obpm * 1.45f) target_bpm *= 0.5f;
        else if (target_bpm < obpm * 0.65f) target_bpm *= 2.0f;
        o->pitch = fmaxf(-0.50f, fminf(0.50f, (target_bpm / obpm) - 1.0f));
        sync_deck_atomics(o);
    }
    sync_deck_atomics(d);
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_set_key_lock(int32_t deck, int32_t enabled) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    G.decks[deck].key_lock = (enabled != 0);
    G.decks[deck].kl_inited = false;
    sync_deck_atomics(&G.decks[deck]);
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_sync(int32_t deck) {
    if (deck < 0 || deck > 1) return;
    int other = 1 - deck;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    Deck *o = &G.decks[other];
    if (d->active && o->active && d->active->bpm > 40.0f && o->active->bpm > 40.0f) {
        float target_bpm = o->active->bpm * (1.0f + o->pitch);
        float my_bpm = d->active->bpm;
        if (target_bpm > my_bpm * 1.45f) target_bpm *= 0.5f;
        else if (target_bpm < my_bpm * 0.65f) target_bpm *= 2.0f;
        float needed_pitch = (target_bpm / my_bpm) - 1.0f;
        d->pitch = fmaxf(-0.50f, fminf(0.50f, needed_pitch));
        d->synced = true;

        double o_beat_f = (60.0 / (double)o->active->bpm) * (double)DJ_SAMPLE_RATE;
        double d_beat_f = (60.0 / (double)d->active->bpm) * (double)DJ_SAMPLE_RATE;
        double o_ph = fmod((o->pos - (double)o->active->first_beat_sec * (double)DJ_SAMPLE_RATE) / o_beat_f, 1.0);
        if (o_ph < 0.0) o_ph += 1.0;
        double d_ph = fmod((d->pos - (double)d->active->first_beat_sec * (double)DJ_SAMPLE_RATE) / d_beat_f, 1.0);
        if (d_ph < 0.0) d_ph += 1.0;
        double delta = o_ph - d_ph;
        if (delta > 0.5) delta -= 1.0;
        if (delta < -0.5) delta += 1.0;
        double target_pos = d->pos + delta * d_beat_f;
        if (target_pos < 1.0) target_pos += d_beat_f;
        begin_deck_xfade(d, target_pos);
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_unsync(int32_t deck) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    G.decks[deck].synced = false;
    sync_deck_atomics(&G.decks[deck]);
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_set_first_beat(int32_t deck) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active) {
        double p = d->quantize_snap ? snap_to_nearest_transient(d->active, d->pos) : d->pos;
        d->active->first_beat_sec = (float)(p / (double)DJ_SAMPLE_RATE);
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_shift_grid(int32_t deck, float delta_ms) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active) {
        float beat_sec = (d->active->bpm > 20.0f) ? (60.0f / d->active->bpm) : 0.5f;
        d->active->first_beat_sec += delta_ms * 0.001f;
        while (d->active->first_beat_sec < 0.0f) d->active->first_beat_sec += beat_sec;
        while (d->active->first_beat_sec >= beat_sec * 4.0f) d->active->first_beat_sec -= beat_sec * 4.0f;
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_scale_bpm(int32_t deck, float factor) {
    if (deck < 0 || deck > 1) return;
    char path_copy[DJ_STR_PATH] = {0};
    float new_bpm = 0.0f;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active && d->active->bpm > 20.0f) {
        float nb = d->active->bpm * factor;
        if (nb >= 45.0f && nb <= 220.0f) {
            d->active->bpm = roundf(nb * 100.0f) / 100.0f;
            new_bpm = d->active->bpm;
            str_copy(path_copy, sizeof(path_copy), d->active->path);
            sync_deck_atomics(d);
        }
    }
    pthread_mutex_unlock(&G.audio_mu);

    if (new_bpm > 20.0f && path_copy[0]) {
        pthread_mutex_lock(&G.data_mu);
        for (int i = 0; i < G.lib_count; i++) {
            if (strcmp(G.lib[i].path, path_copy) == 0) {
                G.lib[i].bpm = new_bpm;
                atomic_fetch_add(&G.lib_gen, 1);
            }
        }
        pthread_mutex_unlock(&G.data_mu);
    }
}

static double loop_beats_to_double(int32_t beats) {
    if (beats == -4) return 0.25;
    if (beats == -2) return 0.5;
    if (beats < 1) return 1.0;
    return (double)beats;
}

void dj_deck_toggle_loop(int32_t deck) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active && d->active->frames > 0) {
        if (d->loop_active) {
            d->loop_active = false;
        } else {
            double bpm = d->active->bpm > 40.0f ? (double)d->active->bpm : 120.0;
            double beat_frames = (60.0 / bpm) * (double)DJ_SAMPLE_RATE;
            double ls = d->quantize_snap ? snap_to_nearest_transient(d->active, d->pos) : d->pos;
            d->loop_start = ls;
            d->loop_end = ls + beat_frames * loop_beats_to_double(d->loop_beats);
            if (d->loop_end > (double)d->active->frames) d->loop_end = (double)d->active->frames;
            d->loop_active = true;
        }
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_activate_loop_beats(int32_t deck, int32_t beats) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    if (d->active && d->active->frames > 0) {
        if (d->loop_active && d->loop_beats == beats) {
            d->loop_active = false;
        } else {
            double bpm = d->active->bpm > 40.0f ? (double)d->active->bpm : 120.0;
            double beat_frames = (60.0 / bpm) * (double)DJ_SAMPLE_RATE;
            d->loop_beats = beats;
            if (!d->loop_active) {
                d->loop_start = d->quantize_snap ? snap_to_nearest_transient(d->active, d->pos) : d->pos;
            }
            d->loop_end = d->loop_start + beat_frames * loop_beats_to_double(beats);
            if (d->loop_end > (double)d->active->frames) d->loop_end = (double)d->active->frames;
            d->loop_active = true;
        }
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_set_loop_beats(int32_t deck, int32_t beats) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[deck];
    d->loop_beats = beats;
    if (d->loop_active && d->active) {
        double bpm = d->active->bpm > 40.0f ? (double)d->active->bpm : 120.0;
        double beat_frames = (60.0 / bpm) * (double)DJ_SAMPLE_RATE;
        d->loop_end = d->loop_start + beat_frames * loop_beats_to_double(beats);
        if (d->loop_end > (double)d->active->frames) d->loop_end = (double)d->active->frames;
    }
    sync_deck_atomics(d);
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_set_gain(int32_t deck, float gain) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    G.decks[deck].gain = fmaxf(0.0f, fminf(1.0f, gain));
    atomic_store_f32(&G.decks[deck].a_gain, G.decks[deck].gain);
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_set_eq(int32_t deck, int32_t band, float val) {
    if (deck < 0 || deck > 1) return;
    val = fmaxf(0.0f, fminf(2.0f, val));
    pthread_mutex_lock(&G.audio_mu);
    if (band == 0) { G.decks[deck].eq_low = val; atomic_store_f32(&G.decks[deck].a_eq_low, val); }
    else if (band == 1) { G.decks[deck].eq_mid = val; atomic_store_f32(&G.decks[deck].a_eq_mid, val); }
    else { G.decks[deck].eq_high = val; atomic_store_f32(&G.decks[deck].a_eq_high, val); }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_set_filter(int32_t deck, float val) {
    if (deck < 0 || deck > 1) return;
    val = fmaxf(-1.0f, fminf(1.0f, val));
    pthread_mutex_lock(&G.audio_mu);
    G.decks[deck].filter_val = val;
    atomic_store_f32(&G.decks[deck].a_filter, val);
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_deck_toggle_kill(int32_t deck, int32_t band) {
    if (deck < 0 || deck > 1) return;
    pthread_mutex_lock(&G.audio_mu);
    if (band == 0) { G.decks[deck].kill_low = !G.decks[deck].kill_low; atomic_store_explicit(&G.decks[deck].a_kill_low, G.decks[deck].kill_low, memory_order_relaxed); }
    else if (band == 1) { G.decks[deck].kill_mid = !G.decks[deck].kill_mid; atomic_store_explicit(&G.decks[deck].a_kill_mid, G.decks[deck].kill_mid, memory_order_relaxed); }
    else { G.decks[deck].kill_high = !G.decks[deck].kill_high; atomic_store_explicit(&G.decks[deck].a_kill_high, G.decks[deck].kill_high, memory_order_relaxed); }
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_set_crossfader(float val) {
    pthread_mutex_lock(&G.audio_mu);
    G.crossfader = fmaxf(-1.0f, fminf(1.0f, val));
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_set_xf_curve(int32_t curve) {
    int32_t c = (curve >= 0 && curve <= 2) ? curve : 0;
    pthread_mutex_lock(&G.audio_mu);
    G.xf_curve = c;
    atomic_store_explicit(&G.a_xf_curve, c, memory_order_relaxed);
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_set_master_vol(float val) {
    pthread_mutex_lock(&G.audio_mu);
    G.master_vol = fmaxf(0.0f, fminf(1.2f, val));
    pthread_mutex_unlock(&G.audio_mu);
}

/* -------------------- Soundboard Controls -------------------- */
void dj_sb_set_poly(int32_t poly) {
    pthread_mutex_lock(&G.audio_mu);
    G.sb_polyphonic = (poly != 0);
    if (!G.sb_polyphonic) {
        /* Choke overlapping voices down to the newest single voice when switching POLY -> MONO! */
        uint64_t newest = 0;
        int keep = -1;
        for (int i = 0; i < DJ_MAX_VOICES; i++) {
            if (G.voices[i].active && !G.voices[i].fading_out && G.voices[i].start_seq >= newest) {
                newest = G.voices[i].start_seq;
                keep = i;
            }
        }
        for (int i = 0; i < DJ_MAX_VOICES; i++) {
            if (i != keep && G.voices[i].active) mark_voice_fading(&G.voices[i]);
        }
    }
    sync_sb_atomics();
    pthread_mutex_unlock(&G.audio_mu);
}

int32_t dj_sb_is_poly(void) { return atomic_load_explicit(&G.a_sb_poly, memory_order_relaxed) ? 1 : 0; }

void dj_sb_set_master_vol(float val) {
    pthread_mutex_lock(&G.audio_mu);
    G.sb_master_vol = fmaxf(0.0f, fminf(1.5f, val));
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_sb_set_pad_vol(int32_t pad, float val) {
    if (pad < 0 || pad >= DJ_MAX_PADS) return;
    float v = fmaxf(0.0f, fminf(1.5f, val));
    pthread_mutex_lock(&G.audio_mu);
    G.pads[pad].volume = v;
    atomic_store_f32(&G.pads[pad].a_volume, v);
    pthread_mutex_unlock(&G.audio_mu);
}

int32_t dj_sb_trigger(int32_t pad) {
    if (pad < 0 || pad >= DJ_MAX_PADS) return 0;
    pthread_mutex_lock(&G.audio_mu);
    SoundPad *sp = &G.pads[pad];
    if (!sp->pcm || sp->frames == 0) {
        pthread_mutex_unlock(&G.audio_mu);
        return 0;
    }

    if (!G.sb_polyphonic) {
        for (int i = 0; i < DJ_MAX_VOICES; i++) {
            if (G.voices[i].active) mark_voice_fading(&G.voices[i]);
        }
    }

    int slot = alloc_voice_slot();
    G.voices[slot].active = true;
    G.voices[slot].fading_out = false;
    G.voices[slot].counted = true;
    G.voices[slot].fade_gain = 1.0f;
    G.voices[slot].pad_index = pad;
    G.voices[slot].pos = 0.0;
    G.voices[slot].pcm = sp->pcm;
    G.voices[slot].frames = sp->frames;
    G.voices[slot].start_seq = ++G.voice_seq;
    sp->active_voices++;
    int32_t count = (int32_t)sp->active_voices;
    sync_sb_atomics();
    pthread_mutex_unlock(&G.audio_mu);
    return count;
}

void dj_sb_stop_pad(int32_t pad) {
    if (pad < 0 || pad >= DJ_MAX_PADS) return;
    pthread_mutex_lock(&G.audio_mu);
    for (int i = 0; i < DJ_MAX_VOICES; i++) {
        if (G.voices[i].active && G.voices[i].pad_index == pad) {
            mark_voice_fading(&G.voices[i]);
        }
    }
    sync_sb_atomics();
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_sb_stop_all(void) {
    pthread_mutex_lock(&G.audio_mu);
    for (int i = 0; i < DJ_MAX_VOICES; i++) {
        if (G.voices[i].active) mark_voice_fading(&G.voices[i]);
    }
    sync_sb_atomics();
    pthread_mutex_unlock(&G.audio_mu);
}

void dj_sb_assign_myinstant(int32_t pad, int32_t mi_index) {
    if (pad < 0 || pad >= DJ_MAX_PADS) return;
    char name[DJ_STR_SHORT], url[DJ_STR_PATH];
    pthread_mutex_lock(&G.data_mu);
    if (mi_index < 0 || mi_index >= G.mi_count) {
        pthread_mutex_unlock(&G.data_mu);
        return;
    }
    str_copy(name, sizeof(name), G.mi_results[mi_index].name);
    str_copy(url, sizeof(url), G.mi_results[mi_index].mp3_url);
    pthread_mutex_unlock(&G.data_mu);
    launch_pad_download(pad, name, url);
}

void dj_mi_preview(int32_t mi_index) {
    char name[DJ_STR_SHORT], url[DJ_STR_PATH];
    pthread_mutex_lock(&G.data_mu);
    if (mi_index < 0 || mi_index >= G.mi_count) {
        pthread_mutex_unlock(&G.data_mu);
        return;
    }
    str_copy(name, sizeof(name), G.mi_results[mi_index].name);
    str_copy(url, sizeof(url), G.mi_results[mi_index].mp3_url);
    pthread_mutex_unlock(&G.data_mu);
    launch_pad_download(-1, name, url);
}

void dj_mi_search(const char *query) {
    if (!query || !query[0]) return;
    pthread_mutex_lock(&G.data_mu);
    G.mi_searching = true;
    str_copy(G.mi_status, sizeof(G.mi_status), "Searching MyInstants...");
    pthread_mutex_unlock(&G.data_mu);
    pthread_t th;
    pthread_create(&th, NULL, myinstants_search_worker, strdup(query));
    pthread_detach(th);
}

/* -------------------- YouTube & Library Helpers -------------------- */
void dj_yt_search(const char *query) {
    if (!query) return;
    while (*query == ' ' || *query == '\t') query++;
    if (!query[0]) {
        atomic_fetch_add(&G.yt_search_gen, 1);
        pthread_mutex_lock(&G.data_mu);
        G.yt_count = 0;
        G.yt_searching = false;
        str_copy(G.yt_status, sizeof(G.yt_status), "Type to search YouTube or paste URL");
        atomic_fetch_add(&G.a_yt_res_gen, 1);
        pthread_mutex_unlock(&G.data_mu);
        return;
    }
    uint64_t g = atomic_fetch_add(&G.yt_search_gen, 1) + 1;
    pthread_mutex_lock(&G.data_mu);
    G.yt_searching = true;
    snprintf(G.yt_status, sizeof(G.yt_status), "Searching \"%s\"...", query);
    pthread_mutex_unlock(&G.data_mu);
    YtSearchReq *req = (YtSearchReq *)malloc(sizeof(YtSearchReq));
    req->query = strdup(query);
    req->gen = g;
    pthread_t th;
    pthread_create(&th, NULL, youtube_search_worker, req);
    pthread_detach(th);
}

void dj_spotify_sync(const char *url) {
    pthread_mutex_lock(&G.data_mu);
    if (G.spotify_syncing) { pthread_mutex_unlock(&G.data_mu); return; }
    G.spotify_syncing = true;
    str_copy(G.spotify_status, sizeof(G.spotify_status), "Syncing Spotify tracks...");
    pthread_mutex_unlock(&G.data_mu);
    pthread_t th;
    pthread_create(&th, NULL, spotify_sync_worker, url && url[0] ? strdup(url) : NULL);
    pthread_detach(th);
}

void dj_deck_load_spotify(int32_t deck, int32_t idx) {
    if (deck < 0 || deck > 1) return;
    SpotifyEntry entry;
    pthread_mutex_lock(&G.data_mu);
    if (idx < 0 || idx >= G.spotify_count) {
        pthread_mutex_unlock(&G.data_mu);
        return;
    }
    entry = G.spotify_tracks[idx];
    pthread_mutex_unlock(&G.data_mu);

    if (entry.local_path[0] && access(entry.local_path, R_OK) == 0) {
        dj_deck_load_file(deck, entry.local_path, entry.title, entry.artist, "Spotify Local");
        return;
    }

    pthread_mutex_lock(&G.ui_mu);
    str_copy(G.decks[deck].load_status, sizeof(G.decks[deck].load_status), "Resolving Spotify -> YT...");
    pthread_mutex_unlock(&G.ui_mu);
    pthread_mutex_lock(&G.audio_mu);
    G.decks[deck].loading = true;
    atomic_store_explicit(&G.decks[deck].a_loading, true, memory_order_relaxed);
    pthread_mutex_unlock(&G.audio_mu);

    LoadJob *job = (LoadJob *)calloc(1, sizeof(LoadJob));
    job->deck_idx = deck;
    str_copy(job->title, sizeof(job->title), entry.title);
    str_copy(job->artist, sizeof(job->artist), entry.artist);
    str_copy(job->genre, sizeof(job->genre), "Spotify");
    job->is_youtube = true;
    snprintf(job->yt_search_query, sizeof(job->yt_search_query), "%s %s", entry.artist, entry.title);
    pthread_t th;
    pthread_create(&th, NULL, deck_load_worker, job);
    pthread_detach(th);
}

void dj_lib_rescan(void) {
    pthread_mutex_lock(&G.data_mu);
    if (G.lib_scanning) { pthread_mutex_unlock(&G.data_mu); return; }
    G.lib_scanning = true;
    pthread_mutex_unlock(&G.data_mu);
    pthread_mutex_lock(&G.watch_mu);
    atomic_store_explicit(&G.force_resync, true, memory_order_relaxed);
    pthread_cond_signal(&G.watch_cv);
    pthread_mutex_unlock(&G.watch_mu);
    pthread_t th;
    pthread_create(&th, NULL, scan_library_worker, NULL);
    pthread_detach(th);
}

void dj_lib_add_local_file(const char *path) {
    if (!path || !path[0]) return;
    struct stat st;
    if (stat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        scan_dir_recursive(path, 1, 0);
        return;
    }
    pthread_mutex_lock(&G.data_mu);
    for (int i = 0; i < G.lib_count; i++) {
        if (strcmp(G.lib[i].path, path) == 0) { pthread_mutex_unlock(&G.data_mu); return; }
    }
    if (G.lib_count < DJ_MAX_TRACKS) {
        LibraryEntry *e = &G.lib[G.lib_count++];
        memset(e, 0, sizeof(*e));
        str_copy(e->path, sizeof(e->path), path);
        e->source = 1;
        infer_metadata_from_path(path, e->title, sizeof(e->title), e->artist, sizeof(e->artist),
                                 e->genre, sizeof(e->genre), &e->bpm, &e->camelot_num, &e->camelot_maj);
        e->duration_sec = (float)st.st_size / 32000.0f;
        if (e->duration_sec < 10.0f) e->duration_sec = 180.0f;
    }
    pthread_mutex_unlock(&G.data_mu);
}

void dj_open_softtseek_app(void) {
    int rc = system("open -a SoFTTSeek >/dev/null 2>&1 &");
    (void)rc;
}

void dj_reveal_last_rec(void) {
    if (!G.last_rec_path[0]) return;
    char esc[DJ_STR_PATH * 2];
    shell_escape(G.last_rec_path, esc, sizeof(esc));
    char cmd[DJ_STR_PATH * 3];
    snprintf(cmd, sizeof(cmd), "open -R %s >/dev/null 2>&1 &", esc);
    int rc = system(cmd);
    (void)rc;
}

/* -------------------- Lock-Free WAV Mix Recording -------------------- */
int32_t dj_toggle_record(void) {
    if (atomic_load(&G.recording)) {
        atomic_store(&G.recording, false);
        atomic_store(&G.rec_thread_run, false);
        pthread_join(G.rec_thread, NULL);
        str_copy(G.last_rec_path, sizeof(G.last_rec_path), G.rec_path);
        return 0;
    } else {
        const char *home = getenv("HOME");
        if (!home) home = "/Users/admin";
        char dir[DJ_STR_PATH];
        snprintf(dir, sizeof(dir), "%s/Music/Sanguine-Recordings", home);
        ensure_dir(dir);
        snprintf(G.rec_path, sizeof(G.rec_path), "%s/sanguine_mix_%llu.wav", dir, (unsigned long long)time(NULL));
        G.rec_fp = fopen(G.rec_path, "wb");
        if (G.rec_fp) {
            write_wav_header(G.rec_fp, 0);
            atomic_store(&G.rec_frames, 0);
            atomic_store(&G.rec_w_idx, 0);
            atomic_store(&G.rec_r_idx, 0);
            atomic_store(&G.rec_thread_run, true);
            atomic_store(&G.recording, true);
            pthread_create(&G.rec_thread, NULL, rec_writer_worker, NULL);
            return 1;
        }
        return 0;
    }
}

/* -------------------- Wait-Free Atomic State Query Getters for Blood UI -------------------- */
int32_t dj_deck_is_playing(int32_t d) { return (d >= 0 && d < 2 && atomic_load_explicit(&G.decks[d].a_playing, memory_order_relaxed)) ? 1 : 0; }
int32_t dj_deck_is_loading(int32_t d) { return (d >= 0 && d < 2 && atomic_load_explicit(&G.decks[d].a_loading, memory_order_relaxed)) ? 1 : 0; }
int32_t dj_deck_has_track(int32_t d) { return (d >= 0 && d < 2 && atomic_load_explicit(&G.decks[d].a_has_track, memory_order_relaxed)) ? 1 : 0; }
int32_t dj_deck_is_snap(int32_t d) { return (d >= 0 && d < 2 && atomic_load_explicit(&G.decks[d].a_snap, memory_order_relaxed)) ? 1 : 0; }
int32_t dj_deck_is_synced(int32_t d) { return (d >= 0 && d < 2 && atomic_load_explicit(&G.decks[d].a_synced, memory_order_relaxed)) ? 1 : 0; }
int32_t dj_deck_is_key_lock(int32_t d) { return (d >= 0 && d < 2 && atomic_load_explicit(&G.decks[d].a_key_lock, memory_order_relaxed)) ? 1 : 0; }
uint64_t dj_deck_wave_gen(int32_t d) { return (d >= 0 && d < 2) ? atomic_load_explicit(&G.decks[d].a_wave_gen, memory_order_relaxed) : 0; }

float dj_deck_pos_sec(int32_t d) {
    if (d < 0 || d > 1 || !atomic_load_explicit(&G.decks[d].a_has_track, memory_order_relaxed)) return 0.0f;
    return (float)(deck_interp_pos_frames(&G.decks[d], NULL) / (double)DJ_SAMPLE_RATE);
}
float dj_deck_dur_sec(int32_t d) {
    if (d < 0 || d > 1 || !atomic_load_explicit(&G.decks[d].a_has_track, memory_order_relaxed)) return 0.0f;
    return (float)((double)atomic_load_explicit(&G.decks[d].a_dur_frames, memory_order_relaxed) / (double)DJ_SAMPLE_RATE);
}
float dj_deck_bpm(int32_t d) {
    if (d < 0 || d > 1 || !atomic_load_explicit(&G.decks[d].a_has_track, memory_order_relaxed)) return 0.0f;
    return atomic_load_f32(&G.decks[d].a_bpm);
}
float dj_deck_first_beat_sec(int32_t d) {
    if (d < 0 || d > 1 || !atomic_load_explicit(&G.decks[d].a_has_track, memory_order_relaxed)) return 0.0f;
    return atomic_load_f32(&G.decks[d].a_first_beat_sec);
}
float dj_deck_beat_phase(int32_t d) {
    if (d < 0 || d > 1 || !atomic_load_explicit(&G.decks[d].a_has_track, memory_order_relaxed)) return 0.0f;
    float bpm = atomic_load_f32(&G.decks[d].a_bpm);
    if (bpm < 40.0f) return 0.0f;
    double beat_f = (60.0 / (double)bpm) * (double)DJ_SAMPLE_RATE;
    double pos = deck_interp_pos_frames(&G.decks[d], NULL);
    double fb = (double)atomic_load_f32(&G.decks[d].a_first_beat_sec) * (double)DJ_SAMPLE_RATE;
    double ph = fmod((pos - fb) / beat_f, 1.0);
    if (ph < 0.0) ph += 1.0;
    return (float)ph;
}
float dj_deck_loop_start_sec(int32_t d) {
    if (d < 0 || d > 1 || !atomic_load_explicit(&G.decks[d].a_has_track, memory_order_relaxed)) return 0.0f;
    return (float)(atomic_load_f64(&G.decks[d].a_loop_start_frames) / (double)DJ_SAMPLE_RATE);
}
float dj_deck_loop_end_sec(int32_t d) {
    if (d < 0 || d > 1 || !atomic_load_explicit(&G.decks[d].a_has_track, memory_order_relaxed)) return 0.0f;
    return (float)(atomic_load_f64(&G.decks[d].a_loop_end_frames) / (double)DJ_SAMPLE_RATE);
}
int32_t dj_deck_camelot_num(int32_t d) {
    if (d < 0 || d > 1 || !atomic_load_explicit(&G.decks[d].a_has_track, memory_order_relaxed)) return 0;
    return atomic_load_explicit(&G.decks[d].a_cam_num, memory_order_relaxed);
}
int32_t dj_deck_camelot_maj(int32_t d) {
    if (d < 0 || d > 1 || !atomic_load_explicit(&G.decks[d].a_has_track, memory_order_relaxed)) return 0;
    return atomic_load_explicit(&G.decks[d].a_cam_maj, memory_order_relaxed);
}
float dj_deck_pitch(int32_t d) { return (d >= 0 && d < 2) ? atomic_load_f32(&G.decks[d].a_pitch) : 0.0f; }
float dj_deck_gain(int32_t d) { return (d >= 0 && d < 2) ? atomic_load_f32(&G.decks[d].a_gain) : 0.0f; }
float dj_deck_filter(int32_t d) { return (d >= 0 && d < 2) ? atomic_load_f32(&G.decks[d].a_filter) : 0.0f; }
float dj_deck_eq(int32_t d, int32_t band) {
    if (d < 0 || d > 1) return 1.0f;
    return band == 0 ? atomic_load_f32(&G.decks[d].a_eq_low) :
           (band == 1 ? atomic_load_f32(&G.decks[d].a_eq_mid) : atomic_load_f32(&G.decks[d].a_eq_high));
}
int32_t dj_deck_kill(int32_t d, int32_t band) {
    if (d < 0 || d > 1) return 0;
    bool k = (band == 0 ? atomic_load_explicit(&G.decks[d].a_kill_low, memory_order_relaxed) :
             (band == 1 ? atomic_load_explicit(&G.decks[d].a_kill_mid, memory_order_relaxed) :
                          atomic_load_explicit(&G.decks[d].a_kill_high, memory_order_relaxed)));
    return k ? 1 : 0;
}
int32_t dj_deck_loop_active(int32_t d) { return (d >= 0 && d < 2 && atomic_load_explicit(&G.decks[d].a_loop_active, memory_order_relaxed)) ? 1 : 0; }
int32_t dj_deck_loop_beats(int32_t d) { return (d >= 0 && d < 2) ? atomic_load_explicit(&G.decks[d].a_loop_beats, memory_order_relaxed) : 4; }
float dj_deck_hot_cue_norm(int32_t d, int32_t slot) {
    if (d < 0 || d > 1 || slot < 0 || slot >= DJ_MAX_CUES) return -1.0f;
    uint64_t df = atomic_load_explicit(&G.decks[d].a_dur_frames, memory_order_relaxed);
    if (df == 0) return -1.0f;
    double hc = atomic_load_f64(&G.decks[d].a_hot_cues[slot]);
    if (hc < 0.0) return -1.0f;
    return (float)(hc / (double)df);
}
float dj_deck_vu(int32_t d, int32_t ch) {
    if (d < 0 || d > 1) return 0.0f;
    return ch == 0 ? atomic_load_f32(&G.decks[d].a_vu_l) : atomic_load_f32(&G.decks[d].a_vu_r);
}
float dj_master_vu(int32_t ch) { return ch == 0 ? atomic_load_f32(&G.a_master_vu_l) : atomic_load_f32(&G.a_master_vu_r); }
int32_t dj_is_recording(void) { return atomic_load(&G.recording) ? 1 : 0; }
float dj_rec_sec(void) { return (float)((double)atomic_load(&G.rec_frames) / (double)DJ_SAMPLE_RATE); }
int32_t dj_xf_curve(void) { return atomic_load_explicit(&G.a_xf_curve, memory_order_relaxed); }
int32_t dj_softtseek_status(void) { return atomic_load_explicit(&G.softtseek_status, memory_order_relaxed); }
int32_t dj_yt_ready(void) { return atomic_load_explicit(&G.yt_ready, memory_order_relaxed); }

static uint64_t copy_str_out(const char *src, uint8_t *dst, size_t cap) {
    if (!dst || cap == 0 || !src) return 0;
    size_t l = strlen(src);
    if (l > cap) l = cap;
    memcpy(dst, src, l);
    return (uint64_t)l;
}

uint64_t dj_last_rec_path(uint8_t *dst, size_t cap) { return copy_str_out(G.last_rec_path, dst, cap); }
uint64_t dj_env_shot_path(uint8_t *dst, size_t cap) {
    const char *p = getenv("REDWAX_SHOT");
    return p ? copy_str_out(p, dst, cap) : 0;
}
uint64_t dj_clock_hhmm(uint8_t *dst, size_t cap) {
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    char buf[16];
    int hr = lt.tm_hour % 12;
    if (hr == 0) hr = 12;
    snprintf(buf, sizeof(buf), "%d:%02d", hr, lt.tm_min);
    return copy_str_out(buf, dst, cap);
}

uint64_t dj_deck_title(int32_t d, uint8_t *dst, size_t cap) {
    if (d < 0 || d > 1) return 0;
    pthread_mutex_lock(&G.ui_mu);
    const char *s = G.decks[d].ui_active ? G.decks[d].ui_active->title : G.decks[d].load_status;
    uint64_t n = copy_str_out(s, dst, cap);
    pthread_mutex_unlock(&G.ui_mu);
    return n;
}
uint64_t dj_deck_artist(int32_t d, uint8_t *dst, size_t cap) {
    if (d < 0 || d > 1) return 0;
    pthread_mutex_lock(&G.ui_mu);
    const char *s = G.decks[d].ui_active ? G.decks[d].ui_active->artist : "";
    uint64_t n = copy_str_out(s, dst, cap);
    pthread_mutex_unlock(&G.ui_mu);
    return n;
}
uint64_t dj_deck_genre(int32_t d, uint8_t *dst, size_t cap) {
    if (d < 0 || d > 1) return 0;
    pthread_mutex_lock(&G.ui_mu);
    const char *s = G.decks[d].ui_active ? G.decks[d].ui_active->genre : "";
    uint64_t n = copy_str_out(s, dst, cap);
    pthread_mutex_unlock(&G.ui_mu);
    return n;
}
uint64_t dj_deck_path(int32_t d, uint8_t *dst, size_t cap) {
    if (d < 0 || d > 1) return 0;
    pthread_mutex_lock(&G.ui_mu);
    const char *s = G.decks[d].ui_active ? G.decks[d].ui_active->path : "";
    uint64_t n = copy_str_out(s, dst, cap);
    pthread_mutex_unlock(&G.ui_mu);
    return n;
}
uint32_t dj_deck_wave_bin(int32_t d, int32_t bin) {
    if (d < 0 || d > 1 || bin < 0 || bin >= DJ_WAVE_BINS) return 0;
    pthread_mutex_lock(&G.ui_mu);
    AudioTrackBuf *tb = G.decks[d].ui_active;
    uint32_t v = 0;
    if (tb) {
        v = ((uint32_t)tb->wave_trans[bin] << 24) | ((uint32_t)tb->wave_low[bin] << 16) |
            ((uint32_t)tb->wave_mid[bin] << 8) | (uint32_t)tb->wave_high[bin];
    }
    pthread_mutex_unlock(&G.ui_mu);
    return v;
}

int32_t dj_sb_pad_voices(int32_t pad) {
    return (pad >= 0 && pad < DJ_MAX_PADS) ? (int32_t)atomic_load_explicit(&G.pads[pad].a_active_voices, memory_order_relaxed) : 0;
}
int32_t dj_sb_total_voices(void) {
    return (int32_t)atomic_load_explicit(&G.a_sb_total_voices, memory_order_relaxed);
}
int32_t dj_sb_pad_loading(int32_t pad) {
    return (pad >= 0 && pad < DJ_MAX_PADS && atomic_load_explicit(&G.pads[pad].a_loading, memory_order_relaxed)) ? 1 : 0;
}
float dj_sb_pad_vol(int32_t pad) {
    return (pad >= 0 && pad < DJ_MAX_PADS) ? atomic_load_f32(&G.pads[pad].a_volume) : 0.9f;
}
uint64_t dj_sb_pad_name(int32_t pad, uint8_t *dst, size_t cap) {
    if (pad < 0 || pad >= DJ_MAX_PADS) return 0;
    return copy_str_out(G.pads[pad].name, dst, cap);
}

int32_t dj_lib_count(void) { return G.lib_count; }
uint64_t dj_lib_gen(void) { return atomic_load(&G.lib_gen); }
int32_t dj_lib_scanning(void) { return G.lib_scanning ? 1 : 0; }
int32_t dj_lib_source(int32_t idx) { return (idx >= 0 && idx < G.lib_count) ? G.lib[idx].source : 1; }
float dj_lib_bpm(int32_t idx) { return (idx >= 0 && idx < G.lib_count) ? G.lib[idx].bpm : 120.0f; }
float dj_lib_dur(int32_t idx) { return (idx >= 0 && idx < G.lib_count) ? G.lib[idx].duration_sec : 180.0f; }
int32_t dj_lib_cam_num(int32_t idx) { return (idx >= 0 && idx < G.lib_count) ? G.lib[idx].camelot_num : 8; }
int32_t dj_lib_cam_maj(int32_t idx) { return (idx >= 0 && idx < G.lib_count) ? G.lib[idx].camelot_maj : 0; }
uint64_t dj_lib_title(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.lib_count) ? copy_str_out(G.lib[idx].title, dst, cap) : 0;
}
uint64_t dj_lib_artist(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.lib_count) ? copy_str_out(G.lib[idx].artist, dst, cap) : 0;
}
uint64_t dj_lib_genre(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.lib_count) ? copy_str_out(G.lib[idx].genre, dst, cap) : 0;
}
uint64_t dj_lib_path(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.lib_count) ? copy_str_out(G.lib[idx].path, dst, cap) : 0;
}

int32_t dj_yt_count(void) { return G.yt_count; }
uint64_t dj_yt_gen(void) { return atomic_load_explicit(&G.a_yt_res_gen, memory_order_relaxed); }
int32_t dj_yt_searching(void) { return G.yt_searching ? 1 : 0; }
float dj_yt_dur(int32_t idx) { return (idx >= 0 && idx < G.yt_count) ? G.yt_results[idx].duration_sec : 0.0f; }
uint64_t dj_yt_title(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.yt_count) ? copy_str_out(G.yt_results[idx].title, dst, cap) : 0;
}
uint64_t dj_yt_channel(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.yt_count) ? copy_str_out(G.yt_results[idx].channel, dst, cap) : 0;
}
uint64_t dj_yt_url(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.yt_count) ? copy_str_out(G.yt_results[idx].url, dst, cap) : 0;
}
uint64_t dj_yt_id(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.yt_count) ? copy_str_out(G.yt_results[idx].id, dst, cap) : 0;
}
uint64_t dj_yt_status(uint8_t *dst, size_t cap) {
    return copy_str_out(G.yt_status, dst, cap);
}

int32_t dj_spotify_count(void) { return G.spotify_count; }
uint64_t dj_spotify_gen(void) { return atomic_load_explicit(&G.spotify_gen, memory_order_relaxed); }
int32_t dj_spotify_syncing(void) { return G.spotify_syncing ? 1 : 0; }
float dj_spotify_dur(int32_t idx) { return (idx >= 0 && idx < G.spotify_count) ? G.spotify_tracks[idx].duration_sec : 0.0f; }
uint64_t dj_spotify_title(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.spotify_count) ? copy_str_out(G.spotify_tracks[idx].title, dst, cap) : 0;
}
uint64_t dj_spotify_artist(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.spotify_count) ? copy_str_out(G.spotify_tracks[idx].artist, dst, cap) : 0;
}
uint64_t dj_spotify_album(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.spotify_count) ? copy_str_out(G.spotify_tracks[idx].album, dst, cap) : 0;
}
uint64_t dj_spotify_local_path(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.spotify_count) ? copy_str_out(G.spotify_tracks[idx].local_path, dst, cap) : 0;
}
uint64_t dj_spotify_uri(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.spotify_count) ? copy_str_out(G.spotify_tracks[idx].uri, dst, cap) : 0;
}
uint64_t dj_spotify_status(uint8_t *dst, size_t cap) {
    return copy_str_out(G.spotify_status, dst, cap);
}
uint64_t dj_spotify_playlist_name(uint8_t *dst, size_t cap) {
    return copy_str_out(G.spotify_playlist, dst, cap);
}

int32_t dj_mi_count(void) { return G.mi_count; }
int32_t dj_mi_searching(void) { return G.mi_searching ? 1 : 0; }
uint64_t dj_mi_name(int32_t idx, uint8_t *dst, size_t cap) {
    return (idx >= 0 && idx < G.mi_count) ? copy_str_out(G.mi_results[idx].name, dst, cap) : 0;
}
uint64_t dj_mi_status(uint8_t *dst, size_t cap) {
    return copy_str_out(G.mi_status, dst, cap);
}

/* -------------------- OTA Beta Auto-Updater (GitHub Manifest + Releases) -------------------- */
static int parse_semver_tuple(const char *s, int *maj, int *min, int *pat) {
    *maj = *min = *pat = 0;
    if (!s) return 0;
    if (*s == 'v' || *s == 'V') s++;
    return sscanf(s, "%d.%d.%d", maj, min, pat) >= 2;
}

static bool semver_is_newer(const char *cand, const char *curr) {
    int cmaj, cmin, cpat, amaj, amin, apat;
    if (!parse_semver_tuple(cand, &cmaj, &cmin, &cpat)) return false;
    if (!parse_semver_tuple(curr, &amaj, &amin, &apat)) return false;
    if (cmaj != amaj) return cmaj > amaj;
    if (cmin != amin) return cmin > amin;
    return cpat > apat;
}

static void *ota_check_worker(void *arg) {
    int silent = (int)(intptr_t)arg;
    const char *override = getenv("SANGUINE_OTA_URL");
    const char *murl = (override && override[0]) ? override : DJ_OTA_MANIFEST_URL;

    char cmd[DJ_STR_PATH * 4];
    snprintf(cmd, sizeof(cmd),
             "python3 -c \"import urllib.request, json, sys; "
             "def grab(u): "
             "  req=urllib.request.Request(u, headers={'User-Agent':'Sanguine-OTA/" DJ_APP_VERSION "'}); "
             "  return json.loads(urllib.request.urlopen(req, timeout=8).read().decode('utf-8','ignore')); "
             "out=None; "
             "try: "
             "  d=grab(sys.argv[1]); "
             "  out=(d.get('version',''), d.get('url',''), d.get('sha256',''), d.get('notes','')); "
             "except Exception: "
             "  try: "
             "    r=grab(sys.argv[2]); "
             "    tag=r.get('tag_name','').lstrip('vV'); "
             "    url=''; "
             "    for a in r.get('assets',[]): "
             "      if a.get('name','').endswith('.zip'): url=a.get('browser_download_url',''); break; "
             "    out=(tag, url, '', (r.get('name') or '').replace('\\n',' ')); "
             "  except Exception: pass; "
             "if out and out[0]: print('\\t'.join([str(x).replace('\\t',' ').replace('\\n',' ') for x in out]))\" "
             "\"%s\" \"%s\" 2>/dev/null",
             murl, DJ_OTA_RELEASES_API);

    FILE *fp = popen(cmd, "r");
    char line[DJ_STR_PATH * 3];
    bool got = false;
    if (fp) {
        if (fgets(line, sizeof(line), fp)) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            if (l > 0) got = true;
        }
        pclose(fp);
    }

    pthread_mutex_lock(&G.data_mu);
    if (!got) {
        if (silent) {
            atomic_store(&G.ota_state, 0);
            str_copy(G.ota_status, sizeof(G.ota_status), "v" DJ_APP_VERSION);
        } else {
            atomic_store(&G.ota_state, -1);
            str_copy(G.ota_status, sizeof(G.ota_status), "Update check offline");
        }
        pthread_mutex_unlock(&G.data_mu);
        return NULL;
    }

    char *p1 = strchr(line, '\t');
    char *p2 = p1 ? strchr(p1 + 1, '\t') : NULL;
    char *p3 = p2 ? strchr(p2 + 1, '\t') : NULL;
    if (p1) *p1 = '\0';
    if (p2) *p2 = '\0';
    if (p3) *p3 = '\0';
    const char *ver = line;
    const char *url = p1 ? p1 + 1 : "";
    const char *sha = p2 ? p2 + 1 : "";
    const char *notes = p3 ? p3 + 1 : "";

    str_copy(G.ota_latest_ver, sizeof(G.ota_latest_ver), ver);
    str_copy(G.ota_download_url, sizeof(G.ota_download_url), url);
    str_copy(G.ota_sha256, sizeof(G.ota_sha256), sha);
    str_copy(G.ota_notes, sizeof(G.ota_notes), notes);

    if (semver_is_newer(ver, DJ_APP_VERSION) && url[0]) {
        atomic_store(&G.ota_state, 2);
        snprintf(G.ota_status, sizeof(G.ota_status), "Update v%s ready", ver);
    } else {
        atomic_store(&G.ota_state, 5);
        snprintf(G.ota_status, sizeof(G.ota_status), "Up to date (v" DJ_APP_VERSION ")");
    }
    pthread_mutex_unlock(&G.data_mu);
    return NULL;
}

static void resolve_current_app_bundle(char *out, size_t cap) {
    char exe[DJ_STR_PATH * 2];
    uint32_t sz = sizeof(exe);
    if (_NSGetExecutablePath(exe, &sz) == 0) {
        char real_p[DJ_STR_PATH * 2];
        if (realpath(exe, real_p)) {
            char *marker = strstr(real_p, ".app/Contents/MacOS/");
            if (marker) {
                marker[4] = '\0';
                str_copy(out, cap, real_p);
                return;
            }
        }
    }
    str_copy(out, cap, "/Applications/Sanguine.app");
}

static void *ota_install_worker(void *arg) {
    (void)arg;
    char url[DJ_STR_PATH], sha[80], ver[32];
    pthread_mutex_lock(&G.data_mu);
    str_copy(url, sizeof(url), G.ota_download_url);
    str_copy(sha, sizeof(sha), G.ota_sha256);
    str_copy(ver, sizeof(ver), G.ota_latest_ver);
    pthread_mutex_unlock(&G.data_mu);

    if (!url[0]) {
        atomic_store(&G.ota_state, -1);
        str_copy(G.ota_status, sizeof(G.ota_status), "No OTA download URL");
        return NULL;
    }

    char bundle_dst[DJ_STR_PATH];
    resolve_current_app_bundle(bundle_dst, sizeof(bundle_dst));

    char work_dir[DJ_STR_PATH];
    snprintf(work_dir, sizeof(work_dir), "/tmp/sanguine_ota_%d", (int)getpid());
    char zip_path[DJ_STR_PATH];
    snprintf(zip_path, sizeof(zip_path), "%s/update.zip", work_dir);
    char ext_dir[DJ_STR_PATH];
    snprintf(ext_dir, sizeof(ext_dir), "%s/extracted", work_dir);

    char cmd[DJ_STR_PATH * 6];
    snprintf(cmd, sizeof(cmd),
             "rm -rf \"%s\" && mkdir -p \"%s\" && curl -fsSL --retry 2 \"%s\" -o \"%s\"",
             work_dir, ext_dir, url, zip_path);
    if (system(cmd) != 0) {
        pthread_mutex_lock(&G.data_mu);
        atomic_store(&G.ota_state, -1);
        str_copy(G.ota_status, sizeof(G.ota_status), "OTA download failed");
        pthread_mutex_unlock(&G.data_mu);
        return NULL;
    }

    if (sha[0]) {
        snprintf(cmd, sizeof(cmd),
                 "got=$(shasum -a 256 \"%s\" | awk '{print $1}'); test \"$got\" = \"%s\"",
                 zip_path, sha);
        if (system(cmd) != 0) {
            pthread_mutex_lock(&G.data_mu);
            atomic_store(&G.ota_state, -1);
            str_copy(G.ota_status, sizeof(G.ota_status), "OTA SHA-256 mismatch");
            pthread_mutex_unlock(&G.data_mu);
            return NULL;
        }
    }

    snprintf(cmd, sizeof(cmd),
             "ditto -xk \"%s\" \"%s\" && test -x \"%s/Sanguine.app/Contents/MacOS/Sanguine\"",
             zip_path, ext_dir, ext_dir);
    if (system(cmd) != 0) {
        pthread_mutex_lock(&G.data_mu);
        atomic_store(&G.ota_state, -1);
        str_copy(G.ota_status, sizeof(G.ota_status), "OTA archive invalid");
        pthread_mutex_unlock(&G.data_mu);
        return NULL;
    }

    pthread_mutex_lock(&G.data_mu);
    atomic_store(&G.ota_state, 4);
    snprintf(G.ota_status, sizeof(G.ota_status), "Installing v%s & relaunching...", ver);
    pthread_mutex_unlock(&G.data_mu);

    /* Atomic swap + quarantine clear + relaunch in detached shell */
    snprintf(cmd, sizeof(cmd),
             "sh -c 'sleep 0.5; "
             "rm -rf \"%s.old\"; "
             "if [ -d \"%s\" ]; then mv \"%s\" \"%s.old\"; fi; "
             "mv \"%s/Sanguine.app\" \"%s\" && xattr -cr \"%s\" && rm -rf \"%s.old\" \"%s\" && open -n \"%s\"' >/dev/null 2>&1 &",
             bundle_dst, bundle_dst, bundle_dst, bundle_dst, ext_dir, bundle_dst, bundle_dst, bundle_dst, work_dir, bundle_dst);
    int _r = system(cmd);
    (void)_r;
    usleep(250000);
    _exit(0);
    return NULL;
}

void dj_ota_check(int32_t silent) {
    int32_t cur = atomic_load(&G.ota_state);
    if (cur == 1 || cur == 3 || cur == 4) return;
    atomic_store(&G.ota_state, 1);
    pthread_mutex_lock(&G.data_mu);
    str_copy(G.ota_status, sizeof(G.ota_status), "Checking beta updates...");
    pthread_mutex_unlock(&G.data_mu);
    pthread_t th;
    pthread_create(&th, NULL, ota_check_worker, (void *)(intptr_t)silent);
    pthread_detach(th);
}

void dj_ota_install(void) {
    int32_t cur = atomic_load(&G.ota_state);
    if (cur != 2) return;
    atomic_store(&G.ota_state, 3);
    pthread_mutex_lock(&G.data_mu);
    str_copy(G.ota_status, sizeof(G.ota_status), "Downloading OTA beta...");
    pthread_mutex_unlock(&G.data_mu);
    pthread_t th;
    pthread_create(&th, NULL, ota_install_worker, NULL);
    pthread_detach(th);
}

int32_t dj_ota_state(void) { return atomic_load(&G.ota_state); }
uint64_t dj_app_version(uint8_t *dst, size_t cap) { return copy_str_out(DJ_APP_VERSION, dst, cap); }
uint64_t dj_ota_latest_ver(uint8_t *dst, size_t cap) {
    pthread_mutex_lock(&G.data_mu);
    uint64_t n = copy_str_out(G.ota_latest_ver, dst, cap);
    pthread_mutex_unlock(&G.data_mu);
    return n;
}
uint64_t dj_ota_status(uint8_t *dst, size_t cap) {
    pthread_mutex_lock(&G.data_mu);
    uint64_t n = copy_str_out(G.ota_status, dst, cap);
    pthread_mutex_unlock(&G.data_mu);
    return n;
}
