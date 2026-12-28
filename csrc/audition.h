#pragma once
#include <stdint.h>
enum { AUDITION_BINS=768 };
uint64_t dj_audition_clear(void);
int dj_audition_load(uint64_t ticket,const char *path,float *bins);
int dj_audition_play(float fraction);
float dj_audition_position(void);
