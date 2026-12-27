#import <CoreML/CoreML.h>
#import <Accelerate/Accelerate.h>
#import <CommonCrypto/CommonDigest.h>
#include "stems.h"

// Meta HTDemucs, john-rocky's Core ML export. Only the model is downloaded.
// Never send a track, file path or metadata to the model host.
static NSString *const modelURL = @"https://github.com/john-rocky/CoreML-Models/releases/download/demucs-v1/HTDemucs_SourceSeparation_F32.mlpackage.zip";
static NSString *const digest = @"f87aea86519c17674587d1356c3c636bbbcb72f85421411330967bb6f58468d8";

static BOOL run(NSString *path, NSArray *args) {
    NSTask *task = [NSTask new];
    task.executableURL = [NSURL fileURLWithPath:path];
    task.arguments = args;
    if (![task launchAndReturnError:nil]) return NO;
    [task waitUntilExit];
    return task.terminationStatus == 0;
}

static BOOL verified(NSString *path) {
    NSData *data = [NSData dataWithContentsOfFile:path options:NSDataReadingMappedIfSafe error:nil];
    if (data.length != 79076899) return NO;
    unsigned char hash[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(data.bytes, (CC_LONG)data.length, hash);
    NSMutableString *hex = [NSMutableString string];
    for (int i=0; i<sizeof hash; i++) [hex appendFormat:@"%02x", hash[i]];
    return [hex isEqual:digest];
}

static MLModel *openModel(NSString *path) {
    MLModelConfiguration *config = [MLModelConfiguration new];
    config.computeUnits = MLComputeUnitsCPUAndGPU;
    return [MLModel modelWithContentsOfURL:[NSURL fileURLWithPath:path] configuration:config error:nil];
}

static MLModel *prepare(StemProgress progress, void *ctx, int *status) {
    NSString *root = [@(getenv("HOME")) stringByAppendingPathComponent:@"Library/Caches/Sanguine"];
    NSString *target = [root stringByAppendingPathComponent:@"htdemucs-f87aea86.mlmodelc"];
    NSFileManager *fm = NSFileManager.defaultManager;
    *status = STEM_MODEL;
    if ([fm fileExistsAtPath:target]) {
        MLModel *existing = openModel(target);
        if (existing) return existing;
        [fm removeItemAtPath:target error:nil];
    }
    NSString *dir = [root stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
    if (![fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil]) return nil;
    @try {
        NSString *archive = [dir stringByAppendingPathComponent:@"model.zip"];
        *status = STEM_DOWNLOAD;
        if (!progress(ctx, STEM_FETCHING) ||
            !run(@"/usr/bin/curl", @[@"-q", @"-fsSL", @"--proto", @"=https", @"--max-time", @"180",
               @"--max-filesize", @"79076899", @"-o", archive, modelURL]) || !verified(archive)) return nil;
        *status = STEM_MODEL;
        if (!progress(ctx, STEM_STARTING) || !run(@"/usr/bin/unzip", @[@"-q",archive,@"-d",dir])) return nil;
        NSString *package = [dir stringByAppendingPathComponent:@"creative_apps/DemucsDemo/DemucsDemo/HTDemucs_SourceSeparation_F32.mlpackage"];
        NSURL *compiled = [MLModel compileModelAtURL:[NSURL fileURLWithPath:package] error:nil];
        if (!compiled) return nil;
        if (![fm moveItemAtURL:compiled toURL:[NSURL fileURLWithPath:target] error:nil])
            [fm removeItemAtURL:compiled error:nil];
        return openModel(target);
    } @finally {
        [fm removeItemAtPath:dir error:nil];
    }
}

// A 7.8 second stereo segment. The network consumes both normalized complex
// STFT planes (real L, imaginary L, real R, imaginary R) and the waveform.
enum { N=343980, Frames=374400, Overlap=48000, FFT=4096, Bins=2048, Hops=336, Hop=1024 };
typedef struct {
    float window[FFT], re[FFT], im[FFT], signal[N];
    FFTSetup fft;
} Scratch;

static float interpolate(const float *samples, int stride, int length, double at) {
    int i = (int)at;
    if (i >= length-1) return samples[(length-1)*stride];
    return samples[i*stride] + (at-i)*(samples[(i+1)*stride]-samples[i*stride]);
}

static void spectrum(Scratch *s, __fp16 *spec) {
    DSPSplitComplex z = {s->re, s->im};
    for (int h=0; h<Hops; h++) {
        for (int i=0; i<FFT; i++) {
            int j = h*Hop + i - 1536;
            if (j<0) j=-j;
            if (j>=N) j=2*N-2-j;
            z.realp[i]=s->signal[j]*s->window[i];
            z.imagp[i]=0;
        }
        vDSP_fft_zip(s->fft,&z,1,12,FFT_FORWARD);
        for (int k=0; k<Bins; k++) {
            spec[k*Hops+h]=z.realp[k]/64;
            spec[(k+Bins)*Hops+h]=z.imagp[k]/64;
        }
    }
}

static void reconstruct(Scratch *s, const __fp16 *spec, int plane, int row, const __fp16 *time) {
    DSPSplitComplex z = {s->re, s->im};
    for (int j=0; j<N; j++) s->signal[j]=time[j];
    for (int h=0; h<Hops; h++) {
        z.realp[Bins]=z.imagp[Bins]=0;
        for (int k=0; k<Bins; k++) {
            z.realp[k]=spec[k*row+h];
            z.imagp[k]=spec[plane+k*row+h];
            if (k) {
                z.realp[FFT-k]=z.realp[k];
                z.imagp[FFT-k]=-z.imagp[k];
            }
        }
        vDSP_fft_zip(s->fft,&z,1,12,FFT_INVERSE);
        // Orthonormal FFT and 75% overlap of squared periodic Hann windows.
        for (int i=0; i<FFT; i++) {
            int j=h*Hop+i-1536;
            if (j>=0 && j<N) s->signal[j]+=z.realp[i]*s->window[i]/96;
        }
    }
}

static BOOL validOutput(MLMultiArray *a, NSArray *shape) {
    return [a.shape isEqual:shape] && a.dataType==MLMultiArrayDataTypeFloat16 && a.strides.lastObject.intValue==1;
}

static int segment(MLModel *model, Scratch *s, const float *pcm, int count, float **parts, uint64_t start) {
    MLMultiArray *wave=[[MLMultiArray alloc] initWithShape:@[@1,@2,@(N)] dataType:MLMultiArrayDataTypeFloat16 error:nil];
    MLMultiArray *freq=[[MLMultiArray alloc] initWithShape:@[@1,@4,@(Bins),@(Hops)] dataType:MLMultiArrayDataTypeFloat16 error:nil];
    if (!wave || !freq) return STEM_MEMORY;
    for (int ch=0; ch<2; ch++) {
        __fp16 *w=(__fp16 *)wave.dataPointer+ch*N;
        for (int i=0; i<N; i++) {
            double at=i*(160.0/147.0);
            s->signal[i]=at<count ? interpolate(pcm+ch,2,count,at) : 0;
            w[i]=s->signal[i];
        }
        spectrum(s,(__fp16 *)freq.dataPointer+ch*2*Bins*Hops);
    }
    id features=[[MLDictionaryFeatureProvider alloc] initWithDictionary:@{@"spectral_magnitude":freq,@"audio_waveform":wave} error:nil];
    id<MLFeatureProvider> result=[model predictionFromFeatures:features error:nil];
    MLMultiArray *t=[result featureValueForName:@"time_output"].multiArrayValue;
    MLMultiArray *f=[result featureValueForName:@"freq_output"].multiArrayValue;
    if (!validOutput(t,@[@1,@8,@(N)]) || !validOutput(f,@[@1,@16,@(Bins),@(Hops)])) return STEM_MODEL;
    // The remaining instruments (Melody) are the exact residual of the mix.
    const int source[]={3,1,0}; // Vocal, Bass, Drums
    for (int p=0; p<3; p++) for (int ch=0; ch<2; ch++) {
        int lane=source[p]*2+ch;
        reconstruct(s,(__fp16 *)f.dataPointer+lane*2*f.strides[1].intValue,
                    f.strides[1].intValue,f.strides[2].intValue,(__fp16 *)t.dataPointer+lane*t.strides[1].intValue);
        float *out=parts[p]+start*2+ch;
        for (int i=0; i<count; i++) {
            float x=interpolate(s->signal,1,N,i*(147.0/160.0));
            if (!isfinite(x) || fabsf(x)>16) return STEM_MODEL;
            float weight=start && i<Overlap ? (float)i/Overlap : 1;
            out[2*i]=weight*x+(1-weight)*out[2*i];
        }
    }
    return 100;
}

int dj_separate_pcm(const float *pcm, uint64_t frames, float **parts, StemProgress progress, void *ctx) {
    @autoreleasepool {
        if (@available(macOS 13.0, *)) {
            int status=STEM_MODEL;
            MLModel *model=prepare(progress,ctx,&status);
            if (!model) return status;
            Scratch *s=malloc(sizeof *s);
            if (!s) return STEM_MEMORY;
            s->fft=vDSP_create_fftsetup(12,kFFTRadix2);
            if (!s->fft) {free(s);return STEM_MEMORY;}
            vDSP_hann_window(s->window,FFT,vDSP_HANN_DENORM);
            for (uint64_t start=0; start<frames; start+=Frames-Overlap) @autoreleasepool {
                if (!progress(ctx,1+start*98/frames)) {status=0;break;}
                int count=(int)MIN(frames-start,Frames);
                status=segment(model,s,pcm+2*start,count,parts,start);
                if (status!=100 || start+count==frames) break;
            }
            vDSP_destroy_fftsetup(s->fft);
            free(s);
            return status;
        }
        return STEM_UNSUPPORTED;
    }
}

// Only completed, local tracks reach this cache. The model revision is part of
// the path. A renamed file hits the cache, while replaced content misses it.
static NSString *stemCachePath(const float *pcm,uint64_t frames) {
    NSString *home=@(getenv("HOME"));
    NSString *dir=[home stringByAppendingPathComponent:@"Library/Caches/Sanguine/Stems-f87aea86"];
    unsigned char hash[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(pcm,(CC_LONG)(frames*2*sizeof(float)),hash);
    NSMutableString *hex=[NSMutableString string];
    for(int i=0;i<sizeof hash;i++) [hex appendFormat:@"%02x",hash[i]];
    return [dir stringByAppendingPathComponent:[hex stringByAppendingPathExtension:@"stems"]];
}

int dj_stem_cache_exists(const float *pcm,uint64_t frames) {
    @autoreleasepool {
        if (!frames || frames>48000*60*8) return 0;
        NSString *cache=[@(getenv("HOME")) stringByAppendingPathComponent:@"Library/Caches/Sanguine/Stems-f87aea86"];
        NSFileManager *fm=NSFileManager.defaultManager;
        return [fm fileExistsAtPath:cache] && [fm fileExistsAtPath:stemCachePath(pcm,frames)];
    }
}

int dj_stem_cache_load(const float *pcm,uint64_t frames,float **parts) {
    @autoreleasepool {
        if (!frames || frames>48000*60*8) return 0;
        NSFileManager *fm=NSFileManager.defaultManager;
        NSString *file=stemCachePath(pcm,frames);
        size_t bytes=frames*2*sizeof(float);
        const size_t size=3*bytes+CC_SHA256_DIGEST_LENGTH;
        if ([fm attributesOfItemAtPath:file error:nil].fileSize!=size) return 0;
        NSData *data=[NSData dataWithContentsOfFile:file options:NSDataReadingMappedIfSafe error:nil];
        if (data.length!=size) return 0;
        unsigned char hash[CC_SHA256_DIGEST_LENGTH];
        const uint8_t *src=data.bytes;
        CC_SHA256(src,(CC_LONG)(3*bytes),hash);
        if (memcmp(hash,src+3*bytes,sizeof hash)!=0) return 0;
        for(int i=0;i<3;i++) {
            const float *samples=(const float *)(src+i*bytes);
            for(uint64_t k=0;k<frames*2;k++) if(!isfinite(samples[k]) || fabsf(samples[k])>16) return 0;
        }
        for(int i=0;i<3;i++) memcpy(parts[i],src+i*bytes,bytes);
        [fm setAttributes:@{NSFileModificationDate:[NSDate date]} ofItemAtPath:file error:nil];
        return 1;
    }
}

static BOOL makeRoom(NSString *dir,uint64_t bytes) {
    NSFileManager *fm=NSFileManager.defaultManager;
    const uint64_t limit=2ULL*1024*1024*1024, reserve=1024ULL*1024*1024;
    NSDictionary *volume=[fm attributesOfFileSystemForPath:dir error:nil];
    uint64_t available=[volume[NSFileSystemFreeSize] unsignedLongLongValue];
    if (available<reserve+bytes) return NO;
    uint64_t total=0;
    NSMutableArray *entries=[NSMutableArray array];
    for(NSString *name in [fm contentsOfDirectoryAtPath:dir error:nil]) {
        if(![name.pathExtension isEqual:@"stems"] || name.length!=70) continue;
        NSString *path=[dir stringByAppendingPathComponent:name];
        NSDictionary *attr=[fm attributesOfItemAtPath:path error:nil];
        if (![attr.fileType isEqual:NSFileTypeRegular]) continue;
        [entries addObject:@[path,attr.fileModificationDate,@(attr.fileSize)]];
        total+=attr.fileSize;
    }
    [entries sortUsingComparator:^NSComparisonResult(NSArray *a,NSArray *b){return [a[1] compare:b[1]];}];
    for(NSArray *entry in entries) {
        if(total+bytes<=limit) break;
        if([fm removeItemAtPath:entry[0] error:nil]) total-=[entry[2] unsignedLongLongValue];
    }
    return total+bytes<=limit;
}

int dj_stem_cache_save(const float *pcm,uint64_t frames,float **parts) {
    @autoreleasepool {
        if (!frames || frames>48000*60*8) return 0;
        NSFileManager *fm=NSFileManager.defaultManager;
        NSString *file=stemCachePath(pcm,frames);
        NSString *dir=file.stringByDeletingLastPathComponent;
        size_t bytes=frames*2*sizeof(float);
        if (![fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil] ||
            !makeRoom(dir,3*bytes+CC_SHA256_DIGEST_LENGTH)) return 0;
        NSString *tmp=[dir stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
        FILE *fp=fopen(tmp.fileSystemRepresentation,"wbx");
        if (!fp) return 0;
        CC_SHA256_CTX ctx;
        CC_SHA256_Init(&ctx);
        BOOL ok=YES;
        for(int i=0;i<3;i++) {
            CC_SHA256_Update(&ctx,parts[i],(CC_LONG)bytes);
            if (fwrite(parts[i],1,bytes,fp)!=bytes) {ok=NO; break;}
        }
        unsigned char hash[CC_SHA256_DIGEST_LENGTH];
        CC_SHA256_Final(hash,&ctx);
        if (ok) ok=fwrite(hash,1,sizeof hash,fp)==sizeof hash;
        if (fclose(fp)) ok=NO;
        if (ok) ok=rename(tmp.fileSystemRepresentation,file.fileSystemRepresentation)==0;
        if (!ok) [fm removeItemAtPath:tmp error:nil];
        return ok;
    }
}
