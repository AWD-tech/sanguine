#pragma once
#include <stdint.h>

enum { SGMaxSections=64, SGChainSize=8, SGEnvelope=512 };
enum { SGIntro, SGGroove, SGBuild, SGDrop, SGBreak, SGHook, SGOutro };
enum { SGJump, SGAppend, SGClear, SGFill, SGAlign };
typedef struct {
    int count;
    double frame[SGMaxSections];
    uint8_t kind[SGMaxSections], peak[SGEnvelope];
} SGSectionMap;
typedef struct {
    int count;
    uint8_t index[SGChainSize];
    double origin, trigger;
} SGSectionChain;
typedef struct {
    SGSectionMap map;
    SGSectionChain chain;
    char title[128];
    uint64_t generation;
    double frames, position, bpm;
    int current, playing, buffering, controlled, cues;
} SGSectionSnapshot;
int dj_section_snapshot(int deck,SGSectionSnapshot *snapshot);
int dj_section_action(int deck,uint64_t generation,int command,int index);
void dj_open_sections(void);

// Keep the first and last sections reachable on the eight automatic pads.
static inline int section_pad_index(int count,int pad) {
    if (pad<0 || pad>=8 || pad>=count) return -1;
    return count<=8 ? pad : ((count-1)*pad+3)/7;
}
enum { SGUnavailable=-1, SGQueueFull=-2, SGTransportBusy=-3, SGNoMatch=-4, SGPlayMismatch=-5 };
