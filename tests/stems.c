// Opt-in Core ML smoke test. Only synthetic signals are used.
#include "../csrc/stems.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
static int progress(void *ptr,int state) {
    if (state>0 && state<100) (*(int *)ptr)++;
    return 1;
}
int main(void) {
    const int n=48000*16;
    float *pcm=calloc(n*2,sizeof(float)), *parts[3];
    for (int i=0;i<3;i++) parts[i]=calloc(n*2,sizeof(float));
    for (int i=0;i<48000*11;i++)
        pcm[i*2]=pcm[i*2+1]=.27*sin(2*M_PI*55*i/48000.);
    int chunks=0;
    int result=dj_separate_pcm(pcm,n,parts,progress,&chunks);
    if (result!=100) { fprintf(stderr,"Separation failed (%d)\n",result); return 1; }
    assert(chunks==3);
    double bass=0, others=0;
    for (int i=0;i<n*2;i++) {
        for(int p=0;p<3;p++) assert(isfinite(parts[p][i]));
        if (i<48000*10*2) {
            bass+=fabs(parts[1][i]);
            others+=fabs(parts[0][i])+fabs(parts[2][i]);
        }
    }
    assert(bass>0.10*48000*10*2 && bass>10*others);
    printf("PASS stereo 55 Hz bass separation across three overlapping segments\n");
    for (int i=0;i<3;i++) free(parts[i]);
    free(pcm);
}
