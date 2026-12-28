#import <AppKit/AppKit.h>
#import <CoreMIDI/CoreMIDI.h>
#import <CoreAudio/CoreAudio.h>
#import <stdatomic.h>
#import "studio.h"
#import "fx_api.h"
extern void dj_deck_nudge(int,float),dj_deck_scrub_begin(int),dj_deck_scrub_move(int,float),dj_deck_scrub_end(int);
extern void dj_deck_seek_norm(int,float),dj_deck_toggle_snap(int),dj_deck_set_pitch(int,float),dj_deck_beatjump(int,int);
extern int dj_deck_is_snap(int),dj_deck_loop_active(int),dj_stem_status(int),dj_stem_mask(int);
extern float dj_deck_hot_cue_norm(int,int);

extern int dj_perform(int, const char *, int, int);
extern int dj_set_output(uint32_t);
extern void dj_deck_set_eq(int,int,float), dj_deck_set_filter(int,float);
extern int dj_is_recording(void);

static NSMutableArray<NSArray *> *events;
static BOOL typing,classic,playKeys;
static NSDictionary *standardKeys,*mixerKeys;
static __weak NSWindow *console;
static NSMutableDictionary<NSNumber *,NSArray *> *held;
static NSMutableDictionary<NSString *,NSArray *> *keys;
static NSMutableArray<NSArray *> *targets;
static NSMutableArray<NSArray *> *sequence;
static BOOL recordingSequence;
static double sequenceStart;
static NSUInteger sequenceGeneration;
static BOOL replayCensor[4];
static double touchTime[4];

NSString *dj_store_file(NSString *name) {
    NSString *folder = [@(getenv("HOME")) stringByAppendingPathComponent:@"Library/Application Support/Sanguine"];
    [NSFileManager.defaultManager createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:nil error:nil];
    return [folder stringByAppendingPathComponent:name];
}

static void queue(NSString *action,int deck,int value) {
    if (events.count < 512) [events addObject:@[action,@(deck),@(value)]];
}

static int inputDeck,inputValue;
uint64_t dj_next_input(char *dest, size_t size) {
    if (!events.count || !size) return 0;
    NSArray *event = events.firstObject;
    [events removeObjectAtIndex:0];
    inputDeck = [event[1] intValue];
    inputValue = [event[2] intValue];
    strlcpy(dest, [event[0] UTF8String],size);
    return strlen(dest);
}
int dj_input_deck(void) { return inputDeck; }
int dj_input_value(void) { return inputValue; }
void dj_set_typing(int value) { typing = value; if (!console && NSApp.mainWindow) console=NSApp.mainWindow; }
int dj_key_layout(void) { return classic?2:playKeys?1:0; }
void dj_set_layout(int mode) {
    classic=mode==2;
    playKeys=mode==1;
    [@{@"classic":@(classic),@"play":@(playKeys)} writeToFile:dj_store_file(@"Keyboard.plist") atomically:YES];
}

static void sendControl(NSArray *binding, BOOL down, int velocity);
static void flip(BOOL replay) {
    ++sequenceGeneration;
    for (int i=0;i<4;i++) if (replayCensor[i]) {
        dj_perform(i,"censor",0,0);
        replayCensor[i]=NO;
    }
    if (!replay) {
        recordingSequence = !recordingSequence;
        if (recordingSequence) { sequence=[NSMutableArray new]; sequenceStart=NSProcessInfo.processInfo.systemUptime; }
        queue(recordingSequence?@"Flip armed · Use cues and censor, then press \\ again":@"Flip saved · Shift + \\ to replay",0,0);
        return;
    }
    recordingSequence=NO;
    if (!sequence.count) { queue(@"Record a Flip first",0,0); return; }
    NSUInteger generation=sequenceGeneration;
    for (NSArray *item in sequence) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, [item[0] doubleValue]*NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            if (generation!=sequenceGeneration) return;
            BOOL down=[item[2] boolValue];
            if ([item[1][0] isEqual:@"censor"]) replayCensor[[item[1][1] intValue]]=down;
            sendControl(item[1],down,127);
            if (item==sequence.lastObject) {
                for (int i=0;i<4;i++) if (replayCensor[i]) {
                    dj_perform(i,"censor",0,0);
                    replayCensor[i]=NO;
                }
            }
        });
    }
    queue(@"Playing Flip",0,0);
}

static void sendControl(NSArray *binding, BOOL down, int velocity) {
    NSString *op=binding[0];
    int d=[binding[1] intValue], v=[binding[2] intValue];
    if (recordingSequence && sequence.count<512 &&
        ((down && [op isEqual:@"hot"]) || [op isEqual:@"censor"])) {
        if (!sequence.count) sequenceStart=NSProcessInfo.processInfo.systemUptime;
        [sequence addObject:@[@(NSProcessInfo.processInfo.systemUptime-sequenceStart), binding, @(down)]];
    }
    if ([op isEqual:@"bend"] || [op isEqual:@"roll"] || [op isEqual:@"censor"]) {
        dj_perform(d,op.UTF8String,v,down);
        return;
    }
    if ([op isEqual:@"eq"]) { dj_deck_set_eq(d,v,velocity/63.5f); return; }
    if ([op isEqual:@"filter"]) { dj_deck_set_filter(d,velocity/63.5f-1); return; }
    if ([op isEqual:@"platter"]) {
        if (!down && !touchTime[d]) return;
        if (down) {touchTime[d]=NSProcessInfo.processInfo.systemUptime;dj_deck_scrub_begin(d);}
        else {touchTime[d]=0;dj_deck_scrub_end(d);}
        return;
    }
    if ([op isEqual:@"faderPlatter"]) {
        if (!touchTime[d]) return;
        double now=NSProcessInfo.processInfo.systemUptime;
        dj_deck_scrub_move(d,fmin(.05,now-touchTime[d])*(velocity-64)/16.);
        touchTime[d]=now;
        return;
    }
    if ([op isEqual:@"faderRim"]) { if(!touchTime[d]) dj_deck_nudge(d,(velocity-64)/256.f);return; }
    if ([op isEqual:@"faderNeedle"]) { if(velocity) dj_deck_seek_norm(d,(velocity-1)/126.f);return; }
    if ([op isEqual:@"faderBrowse"]) {
        int steps=velocity>63?velocity-128:velocity;
        for(int i=0;i<MIN(30,abs(steps));i++) queue(@"row",0,steps<0?-1:1);
        return;
    }
    if ([op isEqual:@"faderPhones"]) {dj_cue_level(velocity*100/127);return;}
    if ([op isEqual:@"faderBlend"]) {dj_cue_blend(velocity*100/127);return;}
    if ([op isEqual:@"faderEffect"]) {
        int limit=v==FX_DIVISION?5:(v==FX_SCOPE || v==FX_TYPE)?4:v==FX_FEEDBACK?90:100;
        dj_fx_set(d,v,(velocity*limit+63)/127);
        return;
    }
    if ([op hasPrefix:@"fader"]) { queue(op,d,velocity);return; }
    if (!down) return;
    if ([op isEqual:@"monitor"]) {dj_cue_toggle(d);return;}
    if ([op isEqual:@"jump"]) {dj_deck_beatjump(d,v);return;}
    if ([op isEqual:@"quantize"]) {dj_deck_toggle_snap(d);return;}
    if ([op isEqual:@"pitchReset"]) {dj_deck_set_pitch(d,0);return;}
    if ([op isEqual:@"syncKey"]) {dj_fx_set(d,FX_SYNC,d^1);return;}
    if ([op isEqual:@"shiftKey"]) {dj_fx_set(d,FX_SEMITONES,v?dj_fx_get(d,FX_SEMITONES)+v:0);return;}
    if ([op isEqual:@"bypass"]) {dj_fx_set(d,FX_BYPASS,!dj_fx_get(d,FX_BYPASS));return;}
    if ([op isEqual:@"layout"]) {
        dj_set_layout(playKeys?0:1);
        queue(playKeys?@"Play keys · Space / Return play individual decks · ⇧ Space plays both":@"Standard keys · W / S play individual decks · Space plays both",0,0);
        return;
    }
    if ([op isEqual:@"flip"]) { flip(v);return; }
    if ([@[@"reverse",@"slot",@"in",@"out",@"cueIn",@"nextCue",@"tempCue",@"reloop"] containsObject:op]) {
        int slot=dj_perform(d,op.UTF8String,v,1);
        if (!slot) queue(@"Load a track first",0,0);
        else if ([op isEqual:@"slot"]) queue([NSString stringWithFormat:@"Deck %d · Loop slot %d",d+1,slot],d,slot);
        return;
    }
    queue(op,d,v);
}

enum { Shift=1, Option=2, Command=4 };
static NSString *chord(int code,int mods) { return [NSString stringWithFormat:@"%d-%d",mods,code]; }
static void bindKey(int code,int mods,NSString *op,int deck,int value) {
    NSString *id=chord(code,mods);
    NSCAssert(!keys[id],@"Shortcut collision %@",id);
    keys[id]=@[op,@(deck),@(value)];
}
static void pair(int a,int b,int mods,NSString *op,int value) {
    bindKey(a,mods,op,0,value); bindKey(b,mods,op,1,value);
}

static void configureKeys(void) {
    // Physical ANSI positions keep shifted punctuation and Option chords stable.
    keys=[NSMutableDictionary new];
    pair(123,124,Shift,@"load",0); pair(123,124,Command,@"load",0);
    pair(123,124,Shift|Command,@"double",0); pair(123,124,Shift|Option,@"eject",0);
    pair(13,1,0,@"play",0); pair(12,0,0,@"reverse",0);
    pair(50,27,Option,@"nextCue",0);
    pair(13,1,Option,@"adjacent",1); pair(12,0,Option,@"adjacent",-1);
    pair(14,2,Option,@"seek",-5); pair(15,3,Option,@"seek",5);
    pair(17,5,0,@"bend",-1); pair(16,4,0,@"bend",1);
    pair(14,2,0,@"pitch",-1); pair(15,3,0,@"pitch",1);
    pair(32,38,0,@"censor",0); pair(96,109,0,@"lock",0);
    bindKey(34,0,@"tempCue",0,0); bindKey(40,0,@"cueIn",1,0);
    bindKey(40,Shift,@"in",1,0); bindKey(34,Shift,@"tempCue",1,0);
    bindKey(42,0,@"flip",0,0); bindKey(42,Shift,@"flip",0,1);
    pair(33,39,0,@"loop",0); pair(33,39,Option,@"reloop",0);
    bindKey(31,0,@"in",0,0); pair(35,37,0,@"out",0);
    pair(31,37,Option,@"slot",1); pair(35,41,Option,@"slot",-1);
    int digits[]={18,19,20,21,23,22,26,28,25,29}, beats[]={1,2,4,8,16};
    for (int i=0;i<10;i++) {
        bindKey(digits[i],0,@"hot",i/5,i%5);
        bindKey(digits[i],Command|Shift,@"clear",i/5,i%5);
        bindKey(digits[i],Option,@"auto",i/5,beats[i%5]);
        bindKey(digits[i],Command|Option,@"roll",i/5,beats[i%5]);
    }
    int samples[]={6,7,8,9,11,45,46,43};
    for(int i=0;i<8;i++) {
        bindKey(samples[i],0,@"pad",0,i);
        bindKey(samples[i],Option,@"stop",0,i);
        bindKey(samples[i],Option|Command,@"sample",0,i);
    }
    bindKey(126,0,@"row",0,-1); bindKey(125,0,@"row",0,1);
    bindKey(126,Command|Shift,@"crate",0,-1); bindKey(125,Command|Shift,@"crate",0,1);
    bindKey(48,0,@"tab",0,0); bindKey(3,Command,@"search",0,0);
    bindKey(15,Command,@"finder",0,0); bindKey(37,Command,@"locate",0,0);
    bindKey(0,Command,@"all",0,0); bindKey(6,Command,@"undo",0,0);
    for(NSNumber *k in @[@51,@117]) {
        bindKey(k.intValue,Command,@"remove",0,0);bindKey(k.intValue,Option,@"remove",0,1);
        bindKey(k.intValue,Shift|Command,@"remove",0,2);
    }
    bindKey(35,Command,@"prepare",0,0); bindKey(45,Command,@"record",0,0);
    bindKey(31,Command,@"open",0,0);
    for(int m=0;m<=1;m++){
        bindKey(24,m,@"zoom",0,1); bindKey(24,m|Command,@"text",0,1);
    }
    bindKey(27,0,@"zoom",0,-1);bindKey(27,Command,@"text",0,-1);
    bindKey(126,Option,@"bpm",0,1);bindKey(125,Option,@"bpm",0,-1);
    bindKey(49,Option,@"grid",0,0);bindKey(53,0,@"exit",0,0);
    bindKey(49,0,@"both",0,0);bindKey(47,0,@"stopAll",0,0);
    bindKey(24,Option,@"layout",0,0);bindKey(24,Option|Shift,@"layout",0,0);
    standardKeys=keys;
    keys=[NSMutableDictionary new];
    // Laptop mixer layer. Keep library commands and the shared cue numbers.
    bindKey(50,0,@"decks",0,0);bindKey(48,0,@"library",0,0);
    pair(49,36,0,@"play",0);pair(49,36,Option,@"cue",0);
    bindKey(49,Shift,@"both",0,0);
    pair(12,31,0,@"bend",-1);pair(13,35,0,@"bend",1);
    pair(12,31,Option,@"pitch",-1);pair(13,35,Option,@"pitch",1);
    pair(17,16,0,@"sync",0);pair(17,16,Option,@"unsync",0);
    pair(18,22,Option,@"loop",0);
    pair(19,26,Option,@"size",-1);pair(20,28,Option,@"size",1);
    bindKey(33,0,@"cut",0,-1);bindKey(30,0,@"cut",0,0);bindKey(42,0,@"cut",0,1);
    bindKey(123,0,@"cross",0,-1);bindKey(124,0,@"cross",0,1);
    int up[]={0,1,2,40,37,41},down[]={6,7,8,43,47,44};
    for(int i=0;i<6;i++) {
        bindKey(up[i],0,@"eqUp",i/3,i%3);bindKey(down[i],0,@"eqDown",i/3,i%3);
        bindKey(up[i],Option,@"resetEq",i/3,i%3);bindKey(down[i],Option,@"kill",i/3,i%3);
    }
    pair(3,38,0,@"stepFilter",1);pair(9,46,0,@"stepFilter",-1);
    pair(3,38,Option,@"resetFilter",0);
    pair(5,4,0,@"level",1);pair(11,45,0,@"level",-1);
    pair(5,4,Option,@"unity",0);
    mixerKeys=keys;
    keys=[standardKeys mutableCopy];
}

static void releaseKeys(void) {
    for (NSArray *b in held.allValues) sendControl(b,NO,0);
    [held removeAllObjects];
}

static NSEvent *shortcut(NSEvent *e) {
    NSNumber *code=@(e.keyCode);
    if (e.type==NSEventTypeKeyUp) {
        if (!held[code]) return e;
        sendControl(held[code],NO,0);
        [held removeObjectForKey:code];
        return nil;
    }
    if (classic || typing || !console || e.window!=console || NSApp.keyWindow!=console || console.attachedSheet) return e;
    int mods=((e.modifierFlags&NSEventModifierFlagShift)?Shift:0) |
        ((e.modifierFlags&NSEventModifierFlagOption)?Option:0) |
        ((e.modifierFlags&(NSEventModifierFlagControl|NSEventModifierFlagCommand))?Command:0);
    NSString *key=chord(e.keyCode,mods);
    NSArray *binding=playKeys?mixerKeys[key]:nil;
    if (!binding && (!playKeys || (mods&Command) || [@[@"hot",@"row",@"zoom",@"layout",@"exit"] containsObject:keys[key][0] ?: @""])) binding=keys[key];
    if (!binding) return e;
    if (!e.isARepeat || [@[@"seek",@"row",@"pitch",@"text",@"zoom",@"stepFilter",@"eqUp",@"eqDown",@"cross",@"level"] containsObject:binding[0]]) {
        // Capture the physical deck on key-down. A bank change while a key is
        // held must release bend, roll and censor on the original deck.
        if (held[code]) binding=held[code];
        else if (dj_deck_base() && [@[@"load",@"double",@"eject",@"play",@"reverse",@"nextCue",@"adjacent",
                 @"seek",@"bend",@"pitch",@"censor",@"lock",@"tempCue",@"cueIn",@"in",@"out",@"loop",@"reloop",
                 @"slot",@"hot",@"clear",@"auto",@"roll",@"cue",@"sync",@"unsync",@"size",@"eqUp",@"eqDown",
                 @"resetEq",@"kill",@"stepFilter",@"resetFilter",@"level",@"unity"] containsObject:binding[0]])
            binding=@[binding[0],@([binding[1] intValue]+dj_deck_base()),binding[2]];
        held[code]=binding;
        sendControl(binding,YES,127);
    }
    return nil;
}

// Blood translates keyboard events directly in its poll loop, before AppKit's
// sendEvent: monitors. Only consume bound console keys at dequeue time. Native
// text fields, dialogs and other windows always keep their own key handling.
// Blood forwards secondary clicks to AppKit without generating a Button.Right
// event. Keep their position for the next presented-scene hit test. Never send
// a synthetic primary click, which could trigger a deck or sample pad.
static NSPoint contextPoint;
static BOOL contextPending;
float dj_take_context_x(void) {
    if (!contextPending) return -1;
    contextPending=NO;
    return contextPoint.x;
}
float dj_context_y(void) {return contextPoint.y;}

@interface SanguineApplication : NSApplication
@end
@implementation SanguineApplication
- (NSEvent *)nextEventMatchingMask:(NSEventMask)mask untilDate:(NSDate *)limit
                            inMode:(NSRunLoopMode)mode dequeue:(BOOL)dequeue {
    NSEvent *e=[super nextEventMatchingMask:mask untilDate:limit inMode:mode dequeue:dequeue];
    if (dequeue && e.type==NSEventTypeRightMouseDown && console && e.window==console &&
        [mode isEqual:NSDefaultRunLoopMode] && !self.modalWindow && !console.attachedSheet) {
        NSView *v=console.contentView;
        NSPoint p=[v convertPoint:e.locationInWindow fromView:nil];
        contextPoint=NSMakePoint(p.x,v.isFlipped?p.y:NSHeight(v.bounds)-p.y);
        contextPending=YES;
    }
    if (dequeue && mask==NSEventMaskAny && [mode isEqual:NSDefaultRunLoopMode] && !self.modalWindow &&
        (e.type==NSEventTypeKeyDown || e.type==NSEventTypeKeyUp) && !shortcut(e)) {
        // Wake the runner even when this key was the only pending event.
        return [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint
            modifierFlags:0 timestamp:e.timestamp windowNumber:e.windowNumber context:nil subtype:0 data1:0 data2:0];
    }
    return e;
}
@end

// Controller callbacks only hand value types to the main queue. All control
// state and the Blood command queue have a single owner.
static MIDIClientRef client;
static MIDIPortRef inputPort;
@interface Controller : NSObject
@property MIDIEndpointRef source,destination;
@property(copy) NSDictionary *backup;
@property(strong) NSMutableDictionary *lamps;
@property(copy) NSString *deviceID;
@property(strong) NSMutableDictionary *mappings;
@property(strong) NSMutableSet *pressed;
@end
@implementation Controller
@end
static Controller *selected;
static NSMutableDictionary<NSNumber *,Controller *> *connected;
static NSMutableDictionary *deviceMaps;
static NSInteger learning=-1;
static uint64_t portGeneration;
static void addTarget(NSString *name, NSString *op, int d, int v) {
    [targets addObject:@[op,@(d),@(v),name]];
}
static void createTargets(void) {
    targets=[NSMutableArray new];
    addTarget(@"Play / pause both",@"both",0,0);
    addTarget(@"Crossfader",@"faderX",0,0);
    addTarget(@"Master volume",@"faderMain",0,0);
    addTarget(@"Soundboard volume",@"faderFX",0,0);
    for(int d=0;d<4;d++){
        NSArray *names=@[@"Play / pause",@"Cue",@"Sync",@"Volume",@"Pitch",@"Low EQ",@"Mid EQ",@"High EQ",@"Filter",@"Loop",@"Key lock",@"Load selection",@"Seek backward",@"Seek forward",@"Reverse",@"Censor",@"Jog wheel (relative CC)"];
        NSArray *ops=@[@"play",@"cue",@"sync",@"faderGain",@"faderPitch",@"eq",@"eq",@"eq",@"filter",@"loop",@"lock",@"load",@"seek",@"seek",@"reverse",@"censor",@"faderJog"];
        for(int i=0;i<names.count;i++) addTarget([NSString stringWithFormat:@"Deck %d · %@",d+1,names[i]],ops[i],d,i==12?-5:i==13?5:i>=5&&i<=7?i-5:0);
        for(int i=0;i<8;i++) addTarget([NSString stringWithFormat:@"Deck %d · Cue %d",d+1,i+1],@"hot",d,i);
    }
    for(int i=0;i<8;i++) addTarget([NSString stringWithFormat:@"Sample %d",i+1],@"pad",0,i);
    addTarget(@"Previous track",@"row",0,-1);addTarget(@"Next track",@"row",0,1);
    addTarget(@"Stop all samples",@"stopAll",0,0);
    for(int d=0;d<4;d++) {
        addTarget([NSString stringWithFormat:@"Deck %d · Jog wheel (CC centered at 64)",d+1],@"faderDial",d,0);
        addTarget([NSString stringWithFormat:@"Deck %d · Eject",d+1],@"eject",d,0);
        addTarget([NSString stringWithFormat:@"Deck %d · Loop in",d+1],@"in",d,0);
        addTarget([NSString stringWithFormat:@"Deck %d · Loop out",d+1],@"out",d,0);
    }
    NSArray *stems=@[@"Prepare",@"Vocal",@"Melody",@"Bass",@"Drums",@"Acapella",@"Instrumental",@"Full mix"];
    for(int d=0;d<4;d++) for(int i=0;i<stems.count;i++)
        addTarget([NSString stringWithFormat:@"Deck %d · Stems · %@",d+1,stems[i]],@"stem",d,i);
    addTarget(@"Headphones · Volume",@"faderPhones",0,0);
    addTarget(@"Headphones · Cue / master mix",@"faderBlend",0,0);
    addTarget(@"Browse · Relative encoder",@"faderBrowse",0,0);
    for(int bank=0;bank<4;bank++) addTarget([NSString stringWithFormat:@"Sampler · Bank %c",'A'+bank],@"bank",0,bank);
    NSArray *extra=@[@[@"Headphone cue",@"monitor"],@[@"Quantize",@"quantize"],@[@"Reset tempo",@"pitchReset"],
        @[@"Platter touch",@"platter"],@[@"Platter velocity",@"faderPlatter"],@[@"Platter rim",@"faderRim"],
        @[@"Needle search",@"faderNeedle"],@[@"Reloop",@"reloop"],@[@"Key sync",@"syncKey"],
        @[@"Key up",@"shiftKey",@1],@[@"Key down",@"shiftKey",@-1],@[@"Reset key",@"shiftKey"],
        @[@"FX bypass",@"bypass"],@[@"FX type",@"faderEffect",@(FX_TYPE)],@[@"FX wet / dry",@"faderEffect",@(FX_MIX)],
        @[@"FX beat division",@"faderEffect",@(FX_DIVISION)],@[@"FX source",@"faderEffect",@(FX_SCOPE)],
        @[@"FX feedback",@"faderEffect",@(FX_FEEDBACK)]];
    for(int d=0;d<4;d++) {
        for(NSArray *item in extra)
            addTarget([NSString stringWithFormat:@"Deck %d · %@",d+1,item[0]],item[1],d,item.count>2?[item[2] intValue]:0);
        for(int n=1;n<=64;n*=2) for(int sign=-1;sign<=1;sign+=2)
            addTarget([NSString stringWithFormat:@"Deck %d · Jump %+d beats",d+1,sign*n],@"jump",d,sign*n);
    }
}
NSArray *dj_target_names(void) {
    NSMutableArray *names=[NSMutableArray new];
    for(NSArray *b in targets) [names addObject:b[3]];
    return names;
}
NSString *dj_mapping(int index) {
    if (!selected.source) return @"Choose a MIDI input first.";
    if (learning>=0) return @"Listening… move a dial or press a pad.";
    for (NSString *key in selected.mappings) if ([selected.mappings[key] isEqual:targets[index][3]]) return key;
    return @"Unassigned";
}
int dj_learning(void) { return (int)learning; }
void dj_learn(int index) { learning=selected.source && index>=0 && index<targets.count?index:-1; }
static void saveMap(void) {
    if (!selected.deviceID) return;
    deviceMaps[selected.deviceID]=selected.mappings;
    [deviceMaps writeToFile:dj_store_file(@"Controllers.plist") atomically:YES];
}
#include "midi_profiles.h"
void dj_forget(int index) {
    clearLamps(selected);
    learning=-1;
    for (NSString *key in selected.mappings.allKeys) if ([selected.mappings[key] isEqual:targets[index][3]]) {
        if ([selected.pressed containsObject:key] && ([targets[index][0] isEqual:@"censor"] || [targets[index][0] isEqual:@"platter"])) sendControl(targets[index],NO,0);
        [selected.pressed removeObject:key];
        [selected.mappings removeObjectForKey:key];
    }
    saveMap();
}

static void midiMessage(Controller *device,int status,int number,int velocity) {
    int kind=status&0xf0;
    if (kind!=0x80 && kind!=0x90 && kind!=0xb0 && kind!=0xe0) return;
    if (kind==0x80) velocity=0;
    if (kind==0xe0) number=0;
    NSString *key=[NSString stringWithFormat:@"Channel %d · %@ %d",(status&15)+1,kind==0xb0?@"CC":kind==0xe0?@"Pitch bend":@"Note",number];
    if (device==selected && learning>=0 && (velocity || kind==0xb0 || kind==0xe0)) {
        int target=(int)learning;
        if ([device.pressed containsObject:key]) {
            for (NSArray *b in targets) if ([device.mappings[key] isEqual:b[3]] && ([b[0] isEqual:@"censor"] || [b[0] isEqual:@"platter"])) sendControl(b,NO,0);
            [device.pressed removeObject:key];
        }
        dj_forget(target);
        device.mappings[key]=targets[target][3];
        saveMap();
        dj_refresh_controls();
        return;
    }
    NSString *name=device.mappings[key];
    if (!name) return;
    for (NSArray *b in targets) if ([b[3] isEqual:name]) {
        BOOL continuous=[b[0] hasPrefix:@"fader"] || [b[0] isEqual:@"eq"] || [b[0] isEqual:@"filter"];
        if (!continuous && velocity && [device.pressed containsObject:key]) return;
        if (velocity) [device.pressed addObject:key]; else [device.pressed removeObject:key];
        sendControl(b,velocity>0,velocity);
        return;
    }
}

NSArray *dj_midi_devices(void) {
    NSMutableArray *devices=[NSMutableArray new];
    for (ItemCount i=0;i<MIDIGetNumberOfSources();i++){
        MIDIEndpointRef src=MIDIGetSource(i);
        CFStringRef label=NULL;
        SInt32 unique=0;
        MIDIObjectGetStringProperty(src,kMIDIPropertyDisplayName,&label);
        MIDIObjectGetIntegerProperty(src,kMIDIPropertyUniqueID,&unique);
        NSString *name=CFBridgingRelease(label) ?: @"MIDI input";
        [devices addObject:@[name,@(src),[NSString stringWithFormat:@"%d",unique]]];
    }
    return devices;
}

static void disconnectDevice(NSNumber *token) {
    Controller *device=connected[token];
    if (selected==device) { learning=-1; selected=nil; }
    clearLamps(device);
    releaseBindings(device);
    MIDIPortDisconnectSource(inputPort,device.source);
    [connected removeObjectForKey:token];
}
BOOL dj_connected(NSString *identifier) {
    for (Controller *device in connected.allValues) if ([device.deviceID isEqual:identifier]) return YES;
    return NO;
}
BOOL dj_connect(NSArray *item) {
    learning=-1;
    if (!item) {
        for (NSNumber *token in connected.allKeys) disconnectDevice(token);
        return YES;
    }
    for (Controller *device in connected.allValues) if ([device.deviceID isEqual:item[2]]) {
        selected=device;
        return YES;
    }
    MIDIEndpointRef src=[item[1] unsignedIntValue];
    if (MIDIPortConnectSource(inputPort,src,(void *)(uintptr_t)++portGeneration)!=noErr) return NO;
    selected=[Controller new];
    selected.source=src;
    selected.deviceID=item[2];
    selected.mappings=[deviceMaps[selected.deviceID] mutableCopy] ?: [NSMutableDictionary new];
    selected.pressed=[NSMutableSet new];
    selected.lamps=[NSMutableDictionary new];
    connected[@(portGeneration)]=selected;
    return YES;
}
NSString *dj_midi_id(void) { return selected.deviceID; }

void dj_start_controls(void) {
    [SanguineApplication sharedApplication];
    events=[NSMutableArray new];
    held=[NSMutableDictionary new];
    connected=[NSMutableDictionary new];
    deviceMaps=[NSMutableDictionary dictionaryWithContentsOfFile:dj_store_file(@"Controllers.plist")] ?: [NSMutableDictionary new];
    NSDictionary *prefs=[NSDictionary dictionaryWithContentsOfFile:dj_store_file(@"Keyboard.plist")];
    classic=[prefs[@"classic"] boolValue];
    playKeys=[prefs[@"play"] boolValue];
    configureKeys();
    createTargets();
    dj_init_skin();
    [NSNotificationCenter.defaultCenter addObserverForName:NSWindowDidResignKeyNotification object:nil queue:nil usingBlock:^(NSNotification *note){
        if(note.object==console) releaseKeys();
    }];
    if (MIDIClientCreateWithBlock(CFSTR("Sanguine"),&client,^(const MIDINotification *note){
        if(note->messageID==kMIDIMsgSetupChanged) dispatch_async(dispatch_get_main_queue(),^{
            NSArray *devices=dj_midi_devices();
            NSArray *destinations=dj_led_destinations();
            for (Controller *controller in connected.allValues) {
                BOOL present=NO;
                for(NSArray *dev in destinations) if([dev[1] unsignedIntValue]==controller.destination) present=YES;
                if(!present) {controller.destination=0;[controller.lamps removeAllObjects];}
            }
            for (NSNumber *token in connected.allKeys) {
                Controller *device=connected[token];
                BOOL found=NO;
                for (NSArray *item in devices)
                    if ([item[1] unsignedIntValue]==device.source && [item[2] isEqual:device.deviceID]) found=YES;
                if (!found) disconnectDevice(token);
            }
            if (!selected) selected=connected.allValues.firstObject;
            dj_refresh_controls();
        });
    })!=noErr) return;
    if (MIDIOutputPortCreate(client,CFSTR("Sanguine pad lights"),&ledPort)==noErr)
        [NSTimer scheduledTimerWithTimeInterval:.05 repeats:YES block:^(NSTimer *t){refreshLamps();}];
    MIDIInputPortCreateWithProtocol(client,CFSTR("Deck controls"),kMIDIProtocol_1_0,&inputPort,
        ^(const MIDIEventList *list,void *ref){
            const MIDIEventPacket *packet=&list->packet[0];
            for(UInt32 p=0;p<list->numPackets;p++,packet=MIDIEventPacketNext(packet)){
                for(UInt32 i=0;i<packet->wordCount;){
                    UInt32 word=packet->words[i];
                    static const int lengths[]={1,1,1,2,2,4,1,1,2,2,2,3,3,4,4,4};
                    i+=lengths[word>>28];
                    if ((word>>28)!=2) continue;
                    dispatch_async(dispatch_get_main_queue(),^{
                        Controller *device=connected[@((uintptr_t)ref)];
                        if(device) midiMessage(device,(word>>16)&255,(word>>8)&127,word&127);
                    });
                }
            }
        });
}
