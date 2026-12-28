// Exercise all four specialist tensor lanes on every Mac without fetching FT.
#import "../csrc/stems.m"
#include <assert.h>

@interface FusedFixture : NSObject
@property(nonatomic, strong) MLMultiArray *time, *freq;
@end

@implementation FusedFixture
- (id<MLFeatureProvider>)predictionFromFeatures:(id<MLFeatureProvider>)input error:(NSError **)error {
    MLMultiArray *mix=[input featureValueForName:@"mix"].multiArrayValue;
    MLMultiArray *freq=[input featureValueForName:@"z_cac"].multiArrayValue;
    assert((validOutput(mix,@[@1,@2,@(N)]) && validOutput(freq,@[@1,@4,@(Bins),@(Hops)])));
    if (!self.time) {
        self.time=[[MLMultiArray alloc] initWithShape:@[@1,@4,@2,@(N)] dataType:MLMultiArrayDataTypeFloat16 error:nil];
        self.freq=[[MLMultiArray alloc] initWithShape:@[@1,@4,@4,@(Bins),@(Hops)] dataType:MLMultiArrayDataTypeFloat16 error:nil];
        memset(self.freq.dataPointer,0,self.freq.count*sizeof(__fp16));
    }
    // Drums 10%, bass 20%, other 30%, vocals 40%.
    for(int source=0;source<4;source++) for(int ch=0;ch<2;ch++)
        for(int i=0;i<N;i++)
            ((__fp16 *)self.time.dataPointer)[(source*2+ch)*N+i]=
                ((__fp16 *)mix.dataPointer)[ch*N+i]*(source+1)*.1f;
    return [[MLDictionaryFeatureProvider alloc] initWithDictionary:@{@"time_out":self.time,@"zout_cac":self.freq} error:nil];
}
@end

int main(void) {
    @autoreleasepool {
        FusedFixture *fixture=[FusedFixture new];
        Scratch *s=calloc(1,sizeof *s);
        s->fft=vDSP_create_fftsetup(12,kFFTRadix2);
        vDSP_hann_window(s->window,FFT,vDSP_HANN_DENORM);
        int n=Frames+4000;
        float *pcm=malloc(2*n*sizeof(float)),*parts[3];
        for(int p=0;p<3;p++) parts[p]=malloc(2*n*sizeof(float));
        for(int i=0;i<n;i++) {
            pcm[2*i]=.3f*sin(i*.022f);
            pcm[2*i+1]=.2f*cos(i*.01f);
        }
        for (int start=0;start<n;start+=Frames*3/4)
            assert(segment((MLModel *)fixture,s,pcm,n,parts,start,STEM_FINE_TUNED,0)==100);
        for (int i=0;i<n*2;i++) {
            assert(fabsf(parts[0][i]-.4f*pcm[i])<.0002f);
            assert(fabsf(parts[1][i]-.2f*pcm[i])<.0002f);
            assert(fabsf(parts[2][i]-.1f*pcm[i])<.0002f);
        }
        for(int p=0;p<3;p++) free(parts[p]);
        free(pcm);
        vDSP_destroy_fftsetup(s->fft);
        free(s);
        puts("PASS HTDemucs FT tensor adapter, stereo source order and overlap (fixture)");
    }
}
