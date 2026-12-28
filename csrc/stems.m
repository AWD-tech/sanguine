#import <CoreML/CoreML.h>
#import <Accelerate/Accelerate.h>
#import <CommonCrypto/CommonDigest.h>
#include "stems.h"
#include <stdatomic.h>

// Meta HTDemucs, john-rocky's Core ML export. Only the model is downloaded.
// Never send a track, file path or metadata to the model host.
static NSString *const modelURL = @"https://github.com/john-rocky/CoreML-Models/releases/download/demucs-v1/HTDemucs_SourceSeparation_F32.mlpackage.zip";
static NSString *const digest = @"f87aea86519c17674587d1356c3c636bbbcb72f85421411330967bb6f58468d8";

// Raindog's fused export runs four source-specific HTDemucs FT models.
static NSString *const ftURL = @"https://huggingface.co/raindog-audio-instruments/htdemucs-ft-fused-coreml/resolve/9161c891578a17759579f8918d515e2630cb7f5a/htdemucs_ft_fused.mlpackage.zip";
static NSString *const ftDigest = @"edecbac3c8610360d8fb0e5370406fdf900742462f7bb66e2f3a6515800614b3";

static _Atomic int selectedQuality;

int dj_stem_ft_supported(void) {
    if (@available(macOS 15.0, *)) return 1;
    return 0;
}

int dj_stem_quality(void) { return atomic_load(&selectedQuality); }
void dj_stem_set_quality(int quality) {
    if (quality==STEM_FINE_TUNED && !dj_stem_ft_supported()) quality=STEM_ENHANCED;
    atomic_store(&selectedQuality, (unsigned)quality<=STEM_FINE_TUNED ? quality : STEM_STANDARD);
}

static BOOL run(NSString *path, NSArray *args) {
    NSTask *task = [NSTask new];
    task.executableURL = [NSURL fileURLWithPath:path];
    task.arguments = args;
    if (![task launchAndReturnError:nil]) return NO;
    [task waitUntilExit];
    return task.terminationStatus == 0;
}

static BOOL verified(NSString *path, NSUInteger bytes, NSString *expected) {
    NSData *data = [NSData dataWithContentsOfFile:path options:NSDataReadingMappedIfSafe error:nil];
    if (data.length != bytes) return NO;
    unsigned char hash[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(data.bytes, (CC_LONG)data.length, hash);
    NSMutableString *hex = [NSMutableString string];
    for (int i=0; i<sizeof hash; i++) [hex appendFormat:@"%02x", hash[i]];
    return [hex isEqual:expected];
}

static MLModel *openModel(NSString *path) {
    MLModelConfiguration *config = [MLModelConfiguration new];
    config.computeUnits = MLComputeUnitsCPUAndGPU;
    return [MLModel modelWithContentsOfURL:[NSURL fileURLWithPath:path] configuration:config error:nil];
}

static MLModel *prepare(StemProgress progress, void *ctx, int *status, BOOL ft) {
    NSString *root = [@(getenv("HOME")) stringByAppendingPathComponent:@"Library/Caches/Sanguine"];
    NSString *target = [root stringByAppendingPathComponent:ft ? @"htdemucs-ft-edecbac3.mlmodelc" : @"htdemucs-f87aea86.mlmodelc"];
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
        NSUInteger size=ft ? 410973255 : 79076899;
        // Allow room for the archive, its extraction and the Core ML compiler.
        if (ft && [[fm attributesOfFileSystemForPath:dir error:nil][NSFileSystemFreeSize] unsignedLongLongValue] < 2000000000) {
            *status=STEM_STORAGE;
            return nil;
        }
        NSString *archive = [dir stringByAppendingPathComponent:@"model.zip"];
        *status = STEM_DOWNLOAD;
        if (!progress(ctx, STEM_FETCHING) ||
            !run(@"/usr/bin/curl", @[@"-q", @"-fsSL", @"--proto", @"=https", @"--max-time", ft?@"600":@"180",
               @"--max-filesize", @(size).stringValue, @"-o", archive, ft?ftURL:modelURL]) ||
            !verified(archive,size,ft?ftDigest:digest)) return nil;
        *status = STEM_MODEL;
        if (!progress(ctx, STEM_STARTING) || !run(@"/usr/bin/unzip", @[@"-q",archive,@"-d",dir])) return nil;
        [fm removeItemAtPath:archive error:nil];
        NSString *package = [dir stringByAppendingPathComponent:ft ? @"htdemucs_ft_fused.mlpackage" :
                            @"creative_apps/DemucsDemo/DemucsDemo/HTDemucs_SourceSeparation_F32.mlpackage"];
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
    float window[FFT], re[FFT], im[FFT], signal[N], source[4][N];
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

// High Quality uses a time-shift ensemble. Slide the input, align both
// predictions back to the original sample clock and average after crossfading.
// The two passes share one set of track-sized outputs.
static int segment(MLModel *model, Scratch *s, const float *pcm, uint64_t frames,
                   float **parts, int64_t start, int quality, int pass) {
    BOOL ft=quality==STEM_FINE_TUNED;
    int overlap=quality==STEM_STANDARD ? Overlap : Frames/4;
    int skip=(int)MAX(0,-start);
    int count=(int)MIN((int64_t)frames-start,Frames);
    int64_t first=start+skip;
    MLMultiArray *wave=[[MLMultiArray alloc] initWithShape:@[@1,@2,@(N)] dataType:MLMultiArrayDataTypeFloat16 error:nil];
    MLMultiArray *freq=[[MLMultiArray alloc] initWithShape:@[@1,@4,@(Bins),@(Hops)] dataType:MLMultiArrayDataTypeFloat16 error:nil];
    if (!wave || !freq) return STEM_MEMORY;
    for (int ch=0; ch<2; ch++) {
        __fp16 *w=(__fp16 *)wave.dataPointer+ch*N;
        for (int i=0; i<N; i++) {
            double at=i*(160.0/147.0)-skip;
            // Extend the endpoints by one interpolation tap so padding cannot
            // attenuate the first or last sample of a shifted segment.
            s->signal[i]=at>-1 && at<count-skip+1 ? interpolate(pcm+2*first+ch,2,count-skip,MAX(at,0)) : 0;
            w[i]=s->signal[i];
        }
        spectrum(s,(__fp16 *)freq.dataPointer+ch*2*Bins*Hops);
    }
    NSDictionary *inputs=ft ? @{@"z_cac":freq,@"mix":wave} : @{@"spectral_magnitude":freq,@"audio_waveform":wave};
    id features=[[MLDictionaryFeatureProvider alloc] initWithDictionary:inputs error:nil];
    id<MLFeatureProvider> result=[model predictionFromFeatures:features error:nil];
    MLMultiArray *t=[result featureValueForName:ft?@"time_out":@"time_output"].multiArrayValue;
    MLMultiArray *f=[result featureValueForName:ft?@"zout_cac":@"freq_output"].multiArrayValue;
    if (!validOutput(t,ft?@[@1,@4,@2,@(N)]:@[@1,@8,@(N)]) ||
        !validOutput(f,ft?@[@1,@4,@4,@(Bins),@(Hops)]:@[@1,@16,@(Bins),@(Hops)])) return STEM_MODEL;
    int d=ft?2:1;
    const int source[]={3,1,0,2}; // Vocal, Bass, Drums, Other
    for (int ch=0; ch<2; ch++) {
        for (int p=0; p<(quality==STEM_STANDARD?3:4); p++) {
            int lane=source[p]*2+ch;
            int ti=ft ? source[p]*t.strides[1].intValue+ch*t.strides[2].intValue : lane*t.strides[1].intValue;
            int fi=ft ? source[p]*f.strides[1].intValue+2*ch*f.strides[2].intValue : lane*2*f.strides[1].intValue;
            reconstruct(s,(__fp16 *)f.dataPointer+fi,f.strides[d].intValue,
                        f.strides[d+1].intValue,(__fp16 *)t.dataPointer+ti);
            memcpy(s->source[p],s->signal,sizeof s->signal);
        }
        for (int i=skip; i<count; i++) {
            double at=i*(147.0/160.0);
            size_t frame=2*(start+i)+ch;
            float weight=1;
            if (start>0 && i<overlap) weight=(float)i/overlap;
            if (start+count<(int64_t)frames && i>=Frames-overlap) weight=(float)(Frames-i)/overlap;
            if (quality==STEM_ENHANCED) weight*=.5f;
            // Project the four estimates onto the input mix. Distributing
            // residual error equally avoids dumping all leakage into Melody.
            float x[4],error=pcm[frame];
            for (int p=0; p<(quality==STEM_STANDARD?3:4); p++) {
                x[p]=interpolate(s->source[p],1,N,at);
                if (!isfinite(x[p]) || fabsf(x[p])>16) return STEM_MODEL;
                error-=x[p];
            }
            for(int p=0; p<3; p++) {
                if (quality!=STEM_STANDARD) x[p]+=.25f*error;
                if (!pass && (start<=0 || i>=overlap)) parts[p][frame]=0;
                parts[p][frame]+=weight*x[p];
            }
        }
    }
    return 100;
}

int dj_separate_pcm(const float *pcm, uint64_t frames, float **parts, StemProgress progress, void *ctx, int quality) {
    @autoreleasepool {
        if (!frames || frames>48000*60*8) return STEM_LENGTH;
        if ((unsigned)quality>STEM_FINE_TUNED ||
            (quality==STEM_FINE_TUNED && !dj_stem_ft_supported())) return STEM_UNSUPPORTED;
        if (@available(macOS 13.0, *)) {
            int status=STEM_MODEL;
            MLModel *model=prepare(progress,ctx,&status,quality==STEM_FINE_TUNED);
            if (!model) return status;
            Scratch *s=malloc(sizeof *s);
            if (!s) return STEM_MEMORY;
            s->fft=vDSP_create_fftsetup(12,kFFTRadix2);
            if (!s->fft) {free(s);return STEM_MEMORY;}
            vDSP_hann_window(s->window,FFT,vDSP_HANN_DENORM);
            int stride=Frames-(quality==STEM_STANDARD ? Overlap : Frames/4);
            int passes=quality==STEM_ENHANCED ? 2 : 1;
            for (int pass=0; pass<passes; pass++) {
                // A 290 ms shift changes both the convolution phase and STFT alignment.
                for (int64_t start=pass ? -13920 : 0; start<(int64_t)frames; start+=stride) @autoreleasepool {
                    int percent=1+(int)((pass*frames+MAX(start,0))*98/(passes*frames));
                    if (!progress(ctx,percent)) {status=0;break;}
                    status=segment(model,s,pcm,frames,parts,start,quality,pass);
                    if (status!=100 || start+Frames>=(int64_t)frames) break;
                }
                if (status!=100) break;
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
static NSString *stemCachePath(const float *pcm,uint64_t frames,int quality) {
    NSString *home=@(getenv("HOME"));
    NSString *dir=[home stringByAppendingPathComponent:@"Library/Caches/Sanguine/Stems-f87aea86"];
    unsigned char hash[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_CTX context;
    CC_SHA256_Init(&context);
    // All modes share the same size budget. Preserve legacy Standard keys.
    if (quality==STEM_ENHANCED) CC_SHA256_Update(&context,"shift-v1",8);
    if (quality==STEM_FINE_TUNED) CC_SHA256_Update(&context,"edecbac3",8);
    CC_SHA256_Update(&context,pcm,(CC_LONG)(frames*2*sizeof(float)));
    CC_SHA256_Final(hash,&context);
    NSMutableString *hex=[NSMutableString string];
    for(int i=0;i<sizeof hash;i++) [hex appendFormat:@"%02x",hash[i]];
    return [dir stringByAppendingPathComponent:[hex stringByAppendingPathExtension:@"stems"]];
}

int dj_stem_cache_exists(const float *pcm,uint64_t frames, int quality) {
    @autoreleasepool {
        if (!frames || frames>48000*60*8) return 0;
        NSString *cache=[@(getenv("HOME")) stringByAppendingPathComponent:@"Library/Caches/Sanguine/Stems-f87aea86"];
        NSFileManager *fm=NSFileManager.defaultManager;
        return [fm fileExistsAtPath:cache] && [fm fileExistsAtPath:stemCachePath(pcm,frames,quality)];
    }
}

int dj_stem_cache_load(const float *pcm,uint64_t frames,float **parts,int quality) {
    @autoreleasepool {
        if (!frames || frames>48000*60*8) return 0;
        NSFileManager *fm=NSFileManager.defaultManager;
        NSString *file=stemCachePath(pcm,frames,quality);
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

static BOOL hasSpace(NSString *dir,uint64_t bytes) {
#ifdef SANGUINE_TEST_STEM_CACHE
    const uint64_t reserve=64ULL*1024*1024; // isolated short PCM fixtures
#else
    const uint64_t reserve=1024ULL*1024*1024;
#endif
    NSDictionary *volume=[NSFileManager.defaultManager attributesOfFileSystemForPath:dir error:nil];
    uint64_t available=[volume[NSFileSystemFreeSize] unsignedLongLongValue];
    return available>=reserve+bytes;
}

int dj_stem_cache_has_space(uint64_t frames) {
    @autoreleasepool {
        return hasSpace(@(getenv("HOME")),frames*6*sizeof(float)+CC_SHA256_DIGEST_LENGTH);
    }
}

static BOOL makeRoom(NSString *dir,uint64_t bytes) {
    NSFileManager *fm=NSFileManager.defaultManager;
    const uint64_t limit=2ULL*1024*1024*1024;
    if (!hasSpace(dir,bytes)) return NO;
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

int dj_stem_cache_save(const float *pcm,uint64_t frames,float **parts,int quality) {
    @autoreleasepool {
        if (!frames || frames>48000*60*8) return 0;
        NSFileManager *fm=NSFileManager.defaultManager;
        NSString *file=stemCachePath(pcm,frames,quality);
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
