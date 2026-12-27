#pragma once
#include <stdint.h>

// Progress 1–99, ready 100. Negative results can be retried.
enum { STEM_DOWNLOAD = -1, STEM_MODEL = -2, STEM_MEMORY = -3, STEM_LENGTH = -4,
       STEM_UNSUPPORTED = -5, STEM_FETCHING = 101, STEM_STARTING = 102, STEM_QUEUED = 103 };
typedef int (*StemProgress)(void *, int);
int dj_separate_pcm(const float *pcm, uint64_t frames, float *parts[3], StemProgress progress, void *context);
int dj_stem_cache_load(const float *pcm, uint64_t frames, float *parts[3]);
int dj_stem_cache_save(const float *pcm, uint64_t frames, float *parts[3]);
int dj_stem_cache_exists(const float *pcm,uint64_t frames);
