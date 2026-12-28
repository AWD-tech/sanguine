#pragma once
#include <stdint.h>

// Progress 1–99, ready 100. Negative results can be retried.
enum { STEM_DOWNLOAD = -1, STEM_MODEL = -2, STEM_MEMORY = -3, STEM_LENGTH = -4,
       STEM_UNSUPPORTED = -5, STEM_STORAGE = -6, STEM_FILE = -7,
       STEM_FETCHING = 101, STEM_STARTING = 102, STEM_QUEUED = 103 };
enum { STEM_STANDARD, STEM_ENHANCED, STEM_FINE_TUNED };
typedef int (*StemProgress)(void *, int);
int dj_stem_quality(void);
void dj_stem_set_quality(int quality);
int dj_stem_ft_supported(void);
int dj_separate_pcm(const float *pcm, uint64_t frames, float *parts[3], StemProgress progress, void *context, int quality);
int dj_stem_cache_load(const float *pcm, uint64_t frames, float *parts[3], int quality);
int dj_stem_cache_save(const float *pcm, uint64_t frames, float *parts[3], int quality);
int dj_stem_cache_exists(const float *pcm, uint64_t frames, int quality);
// Menu action on the main thread. The worker below runs off the main/audio threads.
int dj_stem_prepare_path(const char *path);
int dj_stem_cache_has_space(uint64_t frames);
int dj_stem_cache_file(const char *path, int quality, StemProgress progress, void *context);
