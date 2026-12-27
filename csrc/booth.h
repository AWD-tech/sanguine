// Engine-owned audio routing. Only the main thread can reconfigure the audio
// units. The input and output callbacks communicate through lock-free atomics.
#pragma once
enum { BoothStereo, BoothSplit, BoothPairs };
enum { BoothMaxChannels=64, DVSChannels=16, DVSFrames=8192 };
static struct {
    int mode, masterPair, cuePair;
    _Atomic int monitor[DJ_DECKS];
    _Atomic int level, blend;
    float gain, mix, gate[DJ_DECKS];
    float delay[DJ_LIM_LOOKAHEAD][2];
    unsigned head;
} booth={.level=25,.cuePair=1};
int dj_cue_mode(void) { return booth.mode; }
int dj_cue_master_pair(void) { return booth.masterPair; }
int dj_cue_headphone_pair(void) { return booth.cuePair; }
int dj_cue_enabled(int di) { return (unsigned)di<DJ_DECKS && atomic_load(&booth.monitor[di]); }
void dj_cue_toggle(int di) {
    if ((unsigned)di<DJ_DECKS) atomic_fetch_xor(&booth.monitor[di],1);
}
void dj_cue_level(int percent) { atomic_store(&booth.level,percent<0?0:percent>100?100:percent); }
void dj_cue_blend(int percent) { atomic_store(&booth.blend,percent<0?0:percent>100?100:percent); }
int dj_cue_get_level(void) { return atomic_load(&booth.level); }
int dj_cue_get_blend(void) { return atomic_load(&booth.blend); }
static inline UInt32 booth_channels(void) { return booth.mode==BoothPairs?4:2; }
static inline void booth_cue(int di,float l,float r,float *left,float *right) {
    if (booth.mode==BoothStereo) return;
    float *gate=&booth.gate[di];
    float target=atomic_load_explicit(&booth.monitor[di],memory_order_relaxed);
    *gate+=fmaxf(-1.f/128,fminf(1.f/128,target-*gate));
    *left+=l*(*gate);
    *right+=r*(*gate);
}
static inline void booth_output(float *out,UInt32 i,float ml,float mr,float cl,float cr) {
    if (booth.mode==BoothStereo) { out[2*i]=ml;out[2*i+1]=mr;return; }
    // Match the limiter's lookahead so blending an identical source stays in phase.
    float *pair=booth.delay[booth.head++ % DJ_LIM_LOOKAHEAD];
    booth.gain+=.004f*(.01f*atomic_load_explicit(&booth.level,memory_order_relaxed)-booth.gain);
    booth.mix+=.004f*(.01f*atomic_load_explicit(&booth.blend,memory_order_relaxed)-booth.mix);
    float l=tanhf(booth.gain*((1-booth.mix)*pair[0]+booth.mix*ml));
    float r=tanhf(booth.gain*((1-booth.mix)*pair[1]+booth.mix*mr));
    pair[0]=cl;pair[1]=cr;
    if (booth.mode==BoothSplit) {
        out[2*i]=.5f*(ml+mr);
        out[2*i+1]=.5f*(l+r);
    } else {
        out[4*i]=ml;out[4*i+1]=mr;
        out[4*i+2]=l;out[4*i+3]=r;
    }
}

// Relative vinyl control. Estimate the signed phase advance of the stereo
// quadrature carrier, independent of absolute position codes or amplitude.
typedef struct {
    double dcL,dcR,prevL,prevR,cross,dot,powerL,powerR,correlation;
    unsigned samples;
} Carrier;
static struct {
    AudioUnit unit;
    AudioDeviceID device;
    double rate;
    UInt32 channels;
    float input[DVSFrames*DVSChannels];
    Carrier decoder[DJ_DECKS];
    int pair[DJ_DECKS],hz[DJ_DECKS];
    _Atomic int active[DJ_DECKS],speed[DJ_DECKS],signal[DJ_DECKS];
    _Atomic uint32_t generation[DJ_DECKS];
    _Atomic uint64_t lastInput[DJ_DECKS];
    bool lost[DJ_DECKS];
} vinyl;

static inline bool booth_controlled(int di) {
    return atomic_load_explicit(&vinyl.active[di],memory_order_relaxed)!=0;
}
// Check even when paused. On unplug, a later Play must not resume the
// last speed. The deck stays armed and stationary until input returns.
static inline void booth_check_input(void) {
    uint64_t now=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    for (int di=0;di<DJ_DECKS;di++) {
        uint64_t last=atomic_load_explicit(&vinyl.lastInput[di],memory_order_acquire);
        vinyl.lost[di]=!last || now>last+125000000;
    }
}
static inline double booth_rate(int di,double normal) {
    if (!booth_controlled(di)) return normal;
    return vinyl.lost[di]?0:.0001*atomic_load_explicit(&vinyl.speed[di],memory_order_relaxed);
}
static void booth_analyze(int di,const float *pcm,UInt32 frames,int stride,double sampleRate,int hz) {
    Carrier *c=&vinyl.decoder[di];
    // Four milliseconds at any interface rate keeps response short while
    // rejecting common-mode noise, one-sided signals and low-level hum.
    unsigned span=(unsigned)fmax(32.,round(.004*sampleRate));
    for (UInt32 i=0;i<frames;i++,pcm+=stride) {
        double l=pcm[0],r=pcm[1];
        if (!isfinite(l)||!isfinite(r)) l=r=0;
        c->dcL+=.0005*(l-c->dcL);c->dcR+=.0005*(r-c->dcR);
        l-=c->dcL;r-=c->dcR;
        c->cross+=c->prevL*r-c->prevR*l;
        c->dot+=c->prevL*l+c->prevR*r;
        c->powerL+=l*l;c->powerR+=r*r;c->correlation+=l*r;
        c->prevL=l;c->prevR=r;
        if (++c->samples<span) continue;
        double power=c->powerL+c->powerR;
        double ratio=atan2(c->cross,c->dot)*sampleRate/(2*PI_D*hz);
        bool valid=power>span*1e-6 && fmin(c->powerL,c->powerR)>.045*power &&
            hypot(c->cross,c->dot)>.85*power && fabs(c->correlation)<.46*power &&
            fabs(ratio)>.025 && fabs(ratio)<6.0;
        atomic_store(&vinyl.speed[di],valid?(int)lrint(ratio*10000):0);
        atomic_store(&vinyl.signal[di],(int)fmin(100.,sqrt(power/span)*100.));
        atomic_fetch_add_explicit(&vinyl.generation[di],1,memory_order_release);
        atomic_store_explicit(&vinyl.lastInput[di],clock_gettime_nsec_np(CLOCK_UPTIME_RAW),memory_order_release);
        c->samples=0;c->powerL=c->powerR=c->cross=c->dot=c->correlation=0;
    }
}
static OSStatus booth_input(void *ref,AudioUnitRenderActionFlags *flags,const AudioTimeStamp *ts,
                            UInt32 bus,UInt32 frames,AudioBufferList *unused) {
    (void)ref;(void)bus;(void)unused;
    if (frames>DVSFrames) return kAudioUnitErr_TooManyFramesToProcess;
    AudioBufferList list={.mNumberBuffers=1,.mBuffers={{vinyl.channels,frames*vinyl.channels*sizeof(float),vinyl.input}}};
    OSStatus status=AudioUnitRender(vinyl.unit,flags,ts,1,frames,&list);
    if (status!=noErr) return status;
    if (list.mBuffers[0].mDataByteSize<frames*vinyl.channels*sizeof(float)) return kAudio_ParamError;
    for(int di=0;di<DJ_DECKS;di++) if(vinyl.pair[di]>=0) {
        booth_analyze(di,vinyl.input+2*vinyl.pair[di],frames,vinyl.channels,vinyl.rate,vinyl.hz[di]);
    }
    return noErr;
}
static void booth_shutdown(void) {
    if (vinyl.unit) {
        AudioOutputUnitStop(vinyl.unit);
        AudioUnitUninitialize(vinyl.unit);
        AudioComponentInstanceDispose(vinyl.unit);
        vinyl.unit=NULL;
    }
    vinyl.device=0;
    for (int i=0;i<DJ_DECKS;i++) {
        atomic_store(&vinyl.active[i],0);
        atomic_store(&vinyl.speed[i],0);
        atomic_store(&vinyl.signal[i],0);
        atomic_store(&vinyl.lastInput[i],0);
        atomic_fetch_add(&vinyl.generation[i],1);
    }
}
int dj_dvs_speed(int di) { return (unsigned)di<DJ_DECKS?atomic_load(&vinyl.speed[di]):0; }
int dj_dvs_level(int di) { return (unsigned)di<DJ_DECKS?atomic_load(&vinyl.signal[di]):0; }
uint32_t dj_dvs_sequence(int di) { return (unsigned)di<DJ_DECKS?atomic_load(&vinyl.generation[di]):0; }
int dj_dvs_source(int di) { return (unsigned)di<DJ_DECKS && booth_controlled(di)?vinyl.pair[di]:-1; }
int dj_dvs_hz(int di) { return dj_dvs_source(di)>=0?vinyl.hz[di]:1000; }
uint32_t dj_dvs_device(void) { return vinyl.device; }
int dj_dvs_start(AudioDeviceID device,const int *pairs,const int *hz) {
    if (!device) {booth_shutdown();return 1;}
    if (!pairs || !hz) return 0;
    AudioStreamBasicDescription fmt={0};
    AudioObjectPropertyAddress addr={kAudioDevicePropertyNominalSampleRate,kAudioObjectPropertyScopeGlobal,kAudioObjectPropertyElementMain};
    UInt32 sz=sizeof(fmt.mSampleRate);
    if (AudioObjectGetPropertyData(device,&addr,0,NULL,&sz,&fmt.mSampleRate) || fmt.mSampleRate<16000) return 0;
    unsigned channels=0;
    for(int i=0;i<DJ_DECKS;i++) {
        if(pairs[i]<-1 || pairs[i]>=DVSChannels/2) return 0;
        if(pairs[i]<0) continue;
        if(hz[i]!=1000 && hz[i]!=-1000 && hz[i]!=1200 && hz[i]!=-1200 && hz[i]!=2000 && hz[i]!=-2000) return 0;
        if((unsigned)(2*pairs[i]+2)>channels) channels=2*pairs[i]+2;
    }
    if(!channels) return 0;
    AudioComponentDescription desc={kAudioUnitType_Output,kAudioUnitSubType_HALOutput,kAudioUnitManufacturer_Apple,0,0};
    AudioComponent comp=AudioComponentFindNext(NULL,&desc);
    AudioUnit unit=NULL;
    if(!comp || AudioComponentInstanceNew(comp,&unit)) return 0;
    UInt32 on=1,off=0,maxFrames=DVSFrames;
    AURenderCallbackStruct cb={booth_input,NULL};
    AudioStreamBasicDescription hw={0};
    sz=sizeof hw;
    fmt.mFormatID=kAudioFormatLinearPCM;
    fmt.mFormatFlags=kAudioFormatFlagIsFloat|kAudioFormatFlagIsPacked|kAudioFormatFlagsNativeEndian;
    fmt.mFramesPerPacket=1;fmt.mChannelsPerFrame=channels;
    fmt.mBytesPerPacket=fmt.mBytesPerFrame=sizeof(float)*channels;
    fmt.mBitsPerChannel=32;
    SInt32 map[DVSChannels];
    for(unsigned i=0;i<channels;i++) map[i]=i;
    if (AudioUnitSetProperty(unit,kAudioOutputUnitProperty_EnableIO,kAudioUnitScope_Input,1,&on,sizeof on) ||
        AudioUnitSetProperty(unit,kAudioOutputUnitProperty_EnableIO,kAudioUnitScope_Output,0,&off,sizeof off) ||
        AudioUnitSetProperty(unit,kAudioOutputUnitProperty_CurrentDevice,kAudioUnitScope_Global,0,&device,sizeof device) ||
        AudioUnitGetProperty(unit,kAudioUnitProperty_StreamFormat,kAudioUnitScope_Input,1,&hw,&sz) ||
        hw.mChannelsPerFrame<channels ||
        AudioUnitSetProperty(unit,kAudioUnitProperty_MaximumFramesPerSlice,kAudioUnitScope_Global,0,&maxFrames,sizeof maxFrames) ||
        AudioUnitSetProperty(unit,kAudioUnitProperty_StreamFormat,kAudioUnitScope_Output,1,&fmt,sizeof fmt) ||
        AudioUnitSetProperty(unit,kAudioOutputUnitProperty_ChannelMap,kAudioUnitScope_Output,1,map,channels*sizeof(SInt32)) ||
        AudioUnitSetProperty(unit,kAudioOutputUnitProperty_SetInputCallback,kAudioUnitScope_Global,0,&cb,sizeof cb) ||
        AudioUnitInitialize(unit)) {AudioComponentInstanceDispose(unit);return 0;}
    booth_shutdown();
    vinyl.unit=unit;vinyl.device=device;vinyl.channels=channels;vinyl.rate=fmt.mSampleRate;
    memset(vinyl.decoder,0,sizeof vinyl.decoder);
    for(int i=0;i<DJ_DECKS;i++) {vinyl.pair[i]=pairs[i];vinyl.hz[i]=hz[i];}
    if(AudioOutputUnitStart(unit)) {booth_shutdown();return 0;}
    for(int i=0;i<DJ_DECKS;i++) atomic_store(&vinyl.active[i],pairs[i]>=0);
    return 1;
}
