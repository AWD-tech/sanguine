#import <AppKit/AppKit.h>
#import <CoreAudio/CoreAudio.h>
#import <AVFoundation/AVFoundation.h>
#import "studio.h"

extern void dj_wave_color(int index,int rgb);
extern int dj_is_recording(void);

#define SKIN_COLOR(key,label,rgb) {#key,label,rgb},
static const struct { const char *key, *label; int rgb; } fields[] = {
#include "palette.h"
};
#undef SKIN_COLOR
enum { ColorCount=sizeof(fields)/sizeof(fields[0]) };
static int colors[ColorCount], revision;
static NSString *brand;
static float radius;
static BOOL mono;

int dj_skin_revision(void) { return revision; }
int dj_skin_color(int i) { return i>=0 && i<ColorCount ? colors[i] : 0; }
float dj_skin_radius(void) { return radius; }
int dj_skin_mono(void) { return mono; }
uint64_t dj_skin_brand(char *dst,size_t cap) {
    if (!cap) return 0;
    strlcpy(dst,brand.UTF8String,cap);
    return strlen(dst);
}
static int rgb(NSColor *color) {
    NSColor *c=[color colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    return (int)round(c.redComponent*255)<<16 | (int)round(c.greenComponent*255)<<8 | (int)round(c.blueComponent*255);
}
static NSColor *swatch(int value) {
    return [NSColor colorWithSRGBRed:(value>>16)/255.0 green:((value>>8)&255)/255.0 blue:(value&255)/255.0 alpha:1];
}
static void preset(int index) {
    if (!brand || !index) brand=@"SANGUINE";
    radius=1;
    mono=NO;
    for (int i=0;i<ColorCount;i++) colors[i]=fields[i].rgb;
    if (!index) return;
    // Each scheme has its own surface, ink, platter, wave and pad colors.
    // Rows follow palette.h. Surprise rotates a full palette, preserving contrast.
    static const int schemes[][ColorCount]={
        {
            0x250556,0x500db0,0x3b127f,0x8e46ff,0x49148d,0x23044b,0x340974,0x210749,0x2e095d,0x591aa5,
            0x9124bf,0x58fcff,0x006fac,0xa177ff,0x7844c7,0x5d2bb2,0x8439ea,0x170135,0x583590,
            0xffffff,0xf5eaff,0xcfbafc,0xff476c,0x38ffaf,0xffd331,0x43eaff,0xc5a0ff,
            0xff45cc,0x19f9ff,0x24002c,0xae76f3,0x361265,0x48faff,0xffa435,
            0xff337c,0x13ffda,0xf5cd12,0xff3952,0xff791d,0x2ad0ff,0xffd126,0xf81cab,0x904fff,0x11ff92,0x39faff,
        },
        {
            0xffffde,0xe5ff17,0xf3ff80,0xcbf10e,0xddff00,0xf9ffcd,0xeeff38,0xffffe6,0xf6ffae,0xe1fc4b,
            0x8de6fd,0x004578,0x5ee3ff,0x121b0a,0x80971b,0xecff95,0xc4fb1b,0x111808,0xa6bf39,
            0x0d190d,0x192e16,0x374821,0xe42340,0x00623c,0xffb400,0x004584,0x72fce3,
            0x181f10,0xcfff0b,0x111c06,0x323615,0xf9fff0,0x0040d6,0xb4004e,
            0xff3544,0xbdff00,0x10eaff,0xff1818,0xff7000,0x005cff,0xffea00,0xff005c,0x9220ff,0x00ca68,0x00bcdc,
        },
        {
            0xffefd7,0xff9147,0xffd796,0xff6228,0xffa651,0xfff6d5,0xffb255,0xfff4db,0xffeac4,0xffd896,
            0xffd84e,0x783529,0xff994a,0x43130b,0xe28344,0xffdb96,0xffd258,0x431224,0xdb8a42,
            0x331325,0x4d2123,0x653632,0xd52036,0x005c43,0xffe13c,0x003889,0xe6b24d,
            0xd02e26,0xffe349,0x4b1010,0x981335,0xffd07b,0x0038b6,0xae0039,
            0xff693c,0xffec24,0x14d9ff,0xfb3037,0xff8002,0x2a64ff,0xffd400,0xe8277f,0x8b31ff,0x239254,0x00cce0,
        },
        {
            0xfff2fd,0xff82bb,0xffbcdf,0xff419e,0xffa4d9,0xfff0ff,0xff92db,0xfff2ff,0xffdff4,0xffbada,
            0xa6f4fd,0x7e106d,0x54ebed,0x6c124d,0xc5358c,0xffd4ee,0xffbfea,0x41013b,0xd779bc,
            0x3a033e,0x500f4c,0x772653,0xd7004b,0x00644c,0xffd638,0x003f7f,0x6ae6e9,
            0x801260,0x83fff4,0x39032f,0x6c1560,0xfff2fb,0x0059a4,0xb50052,
            0xff316f,0x00f1ba,0xfee92f,0xfb0b55,0xff720e,0x008aff,0xffe600,0xf32aa8,0x852aff,0x11df6d,0x07e4ee,
        },
        {
            0xffffff,0xc9dfff,0xf8faff,0x0072fe,0xb0d9ff,0xffffff,0xc1edff,0xffffff,0xe4f4ff,0xc7efff,
            0x80d6ff,0x003cb6,0x6de3ff,0x2149a6,0x95b5dd,0xe9f9ff,0x8ff0ff,0x002a72,0x82b4df,
            0x071749,0x142d5b,0x385078,0xeb1747,0x006343,0xffc840,0x003eb3,0x8adaff,
            0x2c51fc,0xffffff,0x0a1f69,0x0061ea,0xf5ffff,0x082ad3,0xc1005d,
            0xff4665,0x47fcab,0x37dcff,0xed2247,0xff8011,0x2e51ff,0xffd11e,0xe31c99,0x8b32f2,0x28de7e,0x05c6fa,
        },
    };
    BOOL surprise=index==6;
    if (surprise) index=1+arc4random_uniform(5);
    memcpy(colors,schemes[index-1],sizeof colors);
    radius=(float[]){1,1.7,0,.65,2.5,1.3}[index];
    mono=index==2;
    if (surprise) {
        CGFloat shift=(40+arc4random_uniform(280))/360.0;
        for (int i=0;i<ColorCount;i++) {
            if (i==22 || i==23 || i==24) continue;
            NSColor *c=swatch(colors[i]);
            colors[i]=rgb([NSColor colorWithHue:fmod(c.hueComponent+shift,1)
                saturation:c.saturationComponent brightness:c.brightnessComponent alpha:1]);
        }
    }
}
static NSData *skinData(void) {
    NSMutableDictionary *map=[NSMutableDictionary new];
    for (int i=0;i<ColorCount;i++) map[@(fields[i].key)]=[NSString stringWithFormat:@"#%06X",colors[i]];
    return [NSJSONSerialization dataWithJSONObject:@{@"version":@1,@"brand":brand,@"mono":@(mono),
        @"radius":@(radius),@"colors":map} options:NSJSONWritingPrettyPrinted|NSJSONWritingSortedKeys error:nil];
}
static BOOL validBrand(NSString *name) {
    return [name isKindOfClass:NSString.class] && name.length && name.length<=18 &&
        [name rangeOfCharacterFromSet:NSCharacterSet.controlCharacterSet].location==NSNotFound &&
        [name stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet].length;
}
static BOOL readSkin(NSURL *file) {
    NSDictionary *attrs=[NSFileManager.defaultManager attributesOfItemAtPath:file.path error:nil];
    if (![attrs.fileType isEqual:NSFileTypeRegular] || !attrs.fileSize || attrs.fileSize>65536) return NO;
    NSData *data=[NSData dataWithContentsOfURL:file];
    NSDictionary *doc=data?[NSJSONSerialization JSONObjectWithData:data options:0 error:nil]:nil;
    if (![doc isKindOfClass:NSDictionary.class] || ![doc[@"version"] isEqual:@1] ||
        !validBrand(doc[@"brand"]) || ![doc[@"colors"] isKindOfClass:NSDictionary.class] ||
        ![doc[@"radius"] isKindOfClass:NSNumber.class] || ![@[@YES,@NO] containsObject:doc[@"mono"]]) return NO;
    float r=[doc[@"radius"] floatValue];
    if (!isfinite(r) || r<0 || r>2.5) return NO;
    int parsed[ColorCount];
    for(int i=0;i<ColorCount;i++) {
        NSString *hex=doc[@"colors"][@(fields[i].key)];
        if (![hex isKindOfClass:NSString.class] || hex.length!=7 ||
            [hex rangeOfString:@"^#[0-9a-fA-F]{6}$" options:NSRegularExpressionSearch].location==NSNotFound) return NO;
        parsed[i]=(int)strtol(hex.UTF8String+1,NULL,16);
    }
    memcpy(colors,parsed,sizeof colors);
    brand=doc[@"brand"];
    radius=r;
    mono=[doc[@"mono"] boolValue];
    return YES;
}
static void updateWaves(void) {
    dj_wave_color(11,colors[17]);
    for (int i=34;i<ColorCount;i++) dj_wave_color(i-34,colors[i]);
    revision++;
}
void dj_init_skin(void) {
    preset(0);
    readSkin([NSURL fileURLWithPath:dj_store_file(@"Skin.json")]);
    updateWaves();
}

static int channelsOn(AudioDeviceID device,BOOL input) {
    if (!device && !input) {
        AudioObjectPropertyAddress def={kAudioHardwarePropertyDefaultOutputDevice,kAudioObjectPropertyScopeGlobal,kAudioObjectPropertyElementMain};
        UInt32 len=sizeof device;
        AudioObjectGetPropertyData(kAudioObjectSystemObject,&def,0,NULL,&len,&device);
    }
    if (!device) return 0;
    AudioObjectPropertyAddress a={kAudioDevicePropertyStreamConfiguration,input?kAudioDevicePropertyScopeInput:kAudioDevicePropertyScopeOutput,kAudioObjectPropertyElementMain};
    UInt32 sz=0;
    if (AudioObjectGetPropertyDataSize(device,&a,0,NULL,&sz) || !sz) return 0;
    NSMutableData *storage=[NSMutableData dataWithLength:sz];
    AudioBufferList *list=storage.mutableBytes;
    if(AudioObjectGetPropertyData(device,&a,0,NULL,&sz,list)) return 0;
    int n=0;
    for(UInt32 i=0;i<list->mNumberBuffers;i++) n+=list->mBuffers[i].mNumberChannels;
    return n;
}
static NSArray *interfaces(BOOL input) {
    NSMutableArray *result=[NSMutableArray arrayWithObject:@[input?@"Choose an input":@"System default",@0]];
    AudioObjectPropertyAddress a={kAudioHardwarePropertyDevices,kAudioObjectPropertyScopeGlobal,kAudioObjectPropertyElementMain};
    UInt32 size=0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject,&a,0,NULL,&size) || !size) return result;
    NSMutableData *data=[NSMutableData dataWithLength:size];
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject,&a,0,NULL,&size,data.mutableBytes)) return result;
    const AudioDeviceID *ids=data.bytes;
    for(UInt32 i=0;i<size/sizeof *ids;i++) {
        UInt32 bytes=0;
        if(channelsOn(ids[i],input)<(input?2:1)) continue;
        AudioObjectPropertyAddress name={kAudioObjectPropertyName,kAudioObjectPropertyScopeGlobal,kAudioObjectPropertyElementMain};
        CFStringRef label=NULL;
        bytes=sizeof label;
        if (!AudioObjectGetPropertyData(ids[i],&name,0,NULL,&bytes,&label) && label)
            [result addObject:@[CFBridgingRelease(label),@(ids[i])]];
    }
    return result;
}

static NSArray *outputs(void) {return interfaces(NO);}
static void populateDevices(NSPopUpButton *menu,NSArray *devices,uint32_t active) {
    [menu removeAllItems];
    NSInteger choice=0;
    for(NSArray *entry in devices) {
        [menu.menu addItemWithTitle:entry[0] action:NULL keyEquivalent:@""];
        if([entry[1] unsignedIntValue]==active) choice=menu.numberOfItems-1;
    }
    [menu selectItemAtIndex:choice];
}

@interface StudioView : NSView
@end
@implementation StudioView
- (BOOL)isFlipped { return YES; }
@end

static NSTextField *label(NSView *view,NSString *text,int x,int y,int width,int size) {
    NSTextField *field=[NSTextField labelWithString:text];
    field.frame=NSMakeRect(x,y,width,22);
    field.font=[NSFont systemFontOfSize:size weight:size>=15?NSFontWeightSemibold:NSFontWeightRegular];
    if(size<=12) field.textColor=NSColor.secondaryLabelColor;
    [view addSubview:field];
    return field;
}
static void message(NSString *text) {
    NSAlert *alert=[NSAlert new];
    alert.messageText=text;
    [alert runModal];
}
@interface Studio : NSObject <NSWindowDelegate> {
    NSPanel *panel;
    NSArray<NSView *> *pages;
    NSSegmentedControl *tabs;
    NSMutableArray<NSColorWell *> *wells;
    NSTextField *nameField,*mapping,*status,*saved;
    NSButton *monoButton,*learnButton,*forgetButton;
    NSPopUpButton *input,*target,*output,*themes,*layout;
    NSSlider *curve;
    NSArray *inputs,*devices;
    NSButton *applyPreset,*undoPreset,*cueChecks[4],*reverseInput[4];
    NSPopUpButton *profile,*channel,*lamps,*routeMode,*masterPair,*cuePair,*vinylInput,*vinylPair[4],*carrier[4];
    NSArray *destinations,*recorders;
    NSSlider *cueSliders[2];
    NSTextField *profileInfo,*cueText[2],*vinylInfo,*signal[4],*deckTitles[4],*deckData[4];
    NSWindow *displayWindow;
    NSProgressIndicator *deckBars[4];
    uint32_t lastSeq[4],same[4];
}
- (void)refresh;
- (void)show;
- (void)showRouting;
@end
static Studio *studio;
void dj_refresh_controls(void) { [studio refresh]; }
void dj_show_studio(void) {
    if (!studio) studio=[Studio new];
    [studio show];
}

void dj_show_hardware(void) {
    dj_show_studio();
    [studio showRouting];
}
@implementation Studio
- (void)showRouting {
    tabs.selectedSegment=2;
    [self changePage:tabs];
}
- (NSButton *)button:(NSString *)title in:(NSView *)view x:(int)x y:(int)y w:(int)w action:(SEL)action {
    NSButton *button=[NSButton buttonWithTitle:title target:self action:action];
    button.frame=NSMakeRect(x,y,w,32);
    [view addSubview:button];
    return button;
}
- (NSPopUpButton *)menu:(NSView *)view x:(int)x y:(int)y w:(int)w action:(SEL)action {
    NSPopUpButton *popup=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(x,y,w,30) pullsDown:NO];
    popup.target=self;
    popup.action=action;
    [view addSubview:popup];
    return popup;
}
- (void)show {
    if (!panel) {
        NSRect frame=NSMakeRect(0,0,740,570);
        panel=[[NSPanel alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable
            backing:NSBackingStoreBuffered defer:NO];
        panel.title=@"Sanguine Studio";
        panel.releasedWhenClosed=NO;
        panel.delegate=self;
        panel.contentView=[[StudioView alloc] initWithFrame:frame];
        [panel center];
        tabs=[NSSegmentedControl segmentedControlWithLabels:@[@"Skins",@"Hardware",@"Cue",@"Vinyl",@"Keys"]
            trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(changePage:)];
        tabs.frame=NSMakeRect(84,14,572,30);
        tabs.selectedSegment=0;
        [panel.contentView addSubview:tabs];
        NSMutableArray *views=[NSMutableArray new];
        for(int i=0;i<tabs.segmentCount;i++){
            StudioView *view=[[StudioView alloc] initWithFrame:NSMakeRect(0,52,740,518)];
            [views addObject:view];
            [panel.contentView addSubview:view];
        }
        pages=views;
        [self buildSkins:pages[0]];
        [self buildHardware:pages[1]];
        [self buildCue:pages[2]];
        [self buildVinyl:pages[3]];
        [self buildKeys:pages[4]];
        [NSTimer scheduledTimerWithTimeInterval:.1 repeats:YES block:^(NSTimer *t){[self updateMonitors];}];
        [self changePage:tabs];
    }
    [self refresh];
    [layout selectItemAtIndex:dj_key_layout()];
    [panel makeKeyAndOrderFront:nil];
}
- (void)windowWillClose:(NSNotification *)note { dj_learn(-1); [NSApp.mainWindow makeKeyWindow]; }
- (void)changePage:(id)sender {
    for(int i=0;i<pages.count;i++) pages[i].hidden=i!=tabs.selectedSegment;
    if (tabs.selectedSegment!=1) dj_learn(-1);
    [self refresh];
}
- (void)buildSkins:(NSView *)v {
    label(v,@"Your console",26,12,210,20);
    themes=[self menu:v x:295 y:6 w:162 action:@selector(selectPreset:)];
    [themes addItemsWithTitles:@[@"Choose a preset",@"Sanguine",@"Ultraviolet",@"Acid Lime",@"Tangerine",@"Bubblegum",@"Glacier"]];
    [self button:@"Surprise me" in:v x:460 y:5 w:133 action:@selector(shuffle:)];
    [self button:@"Reset" in:v x:599 y:5 w:117 action:@selector(reset:)];
    label(v,@"Display name",26,55,105,13);
    nameField=[[NSTextField alloc] initWithFrame:NSMakeRect(127,51,182,25)];
    nameField.target=self;
    nameField.action=@selector(rename:);
    [(NSTextFieldCell *)nameField.cell setSendsActionOnEndEditing:YES];
    [v addSubview:nameField];
    label(v,@"Corners",338,55,80,13);
    curve=[NSSlider sliderWithValue:1 minValue:0 maxValue:2.5 target:self action:@selector(round:)];
    curve.frame=NSMakeRect(404,53,117,22);
    [v addSubview:curve];
    monoButton=[NSButton checkboxWithTitle:@"Mono library font" target:self action:@selector(font:)];
    monoButton.frame=NSMakeRect(553,51,166,24);
    [v addSubview:monoButton];
    wells=[NSMutableArray new];
    for(int i=0;i<ColorCount;i++) {
        int x=26+139*(i/9),y=104+37*(i%9);
        NSColorWell *well=[[NSColorWell alloc] initWithFrame:NSMakeRect(x,y,34,25)];
        well.tag=i;
        well.target=self;
        well.action=@selector(paint:);
        [v addSubview:well];
        [wells addObject:well];
        label(v,@(fields[i].label),x+40,y+4,99,12);
    }
    saved=label(v,@"Auto-save is on. Text adjusts for contrast.",26,465,405,12);
    [self button:@"Import…" in:v x:451 y:456 w:125 action:@selector(load:)];
    [self button:@"Export…" in:v x:581 y:456 w:134 action:@selector(share:)];
    [self syncSkin];
}
- (void)syncSkin {
    nameField.stringValue=brand;
    curve.floatValue=radius;
    monoButton.state=mono;
    for (int i=0;i<ColorCount;i++) wells[i].color=swatch(colors[i]);
}
- (void)save {
    updateWaves();
    saved.stringValue=[skinData() writeToFile:dj_store_file(@"Skin.json") atomically:YES]?
        @"Saved. Text adjusts automatically for contrast.":@"Couldn’t save skin. Export a copy to keep your changes.";
}
- (void)apply:(int)i { preset(i); [self syncSkin]; [self save]; [themes selectItemAtIndex:0]; }
- (void)selectPreset:(NSPopUpButton *)b { if (b.indexOfSelectedItem) [self apply:(int)b.indexOfSelectedItem-1]; }
- (void)shuffle:(id)b { [self apply:6]; }
- (void)reset:(id)b { [self apply:0]; }
- (void)rename:(NSTextField *)f {
    if (!validBrand(f.stringValue)) { f.stringValue=brand; saved.stringValue=@"Use 1–18 characters for your display name."; return; }
    brand=f.stringValue;
    [self save];
}
- (void)font:(NSButton *)b { mono=b.state==NSControlStateValueOn; [self save]; }
- (void)round:(NSSlider *)s { radius=s.floatValue; [self save]; }
- (void)paint:(NSColorWell *)w { colors[w.tag]=rgb(w.color); [self save]; }
- (void)load:(id)sender {
    NSOpenPanel *box=NSOpenPanel.openPanel;
    box.allowedFileTypes=@[@"json"];
    [box beginSheetModalForWindow:panel completionHandler:^(NSModalResponse response){
        if (response!=NSModalResponseOK) return;
        if (!readSkin(box.URL)) { message(@"Choose a valid Sanguine skin JSON file."); return; }
        [self syncSkin];
        [self save];
    }];
}
- (void)share:(id)sender {
    NSSavePanel *box=NSSavePanel.savePanel;
    box.allowedFileTypes=@[@"json"];
    box.nameFieldStringValue=@"Sanguine Skin.json";
    [box beginSheetModalForWindow:panel completionHandler:^(NSModalResponse response){
        if (response==NSModalResponseOK && ![skinData() writeToURL:box.URL atomically:YES]) message(@"Couldn’t export this skin.");
    }];
}
#include "booth_panel.h"
- (void)setup:(id)sender {
    NSWorkspace *ws=NSWorkspace.sharedWorkspace;
    NSURL *url=[ws URLForApplicationWithBundleIdentifier:@"com.apple.audio.AudioMIDISetup"];
    if (url) [ws openURL:url]; else message(@"Open Audio MIDI Setup from Applications → Utilities.");
}
- (void)rescan:(id)sender { [self refresh]; }
- (void)refresh {
    if (!target) return;
    inputs=dj_midi_devices();
    [input removeAllItems];
    [input addItemWithTitle:dj_midi_id()?@"Disconnect all":@"Off"];
    int selected=0;
    for (NSArray *item in inputs) {
        [input.menu addItemWithTitle:dj_connected(item[2])?[@"●  " stringByAppendingString:item[0]]:item[0] action:NULL keyEquivalent:@""];
        if ([item[2] isEqual:dj_midi_id()]) selected=(int)input.numberOfItems-1;
    }
    [input selectItemAtIndex:selected];
    destinations=dj_led_destinations();
    populateDevices(lamps,destinations,dj_led_destination());
    devices=outputs();
    populateDevices(output,devices,dj_output_device());
    [routeMode selectItemAtIndex:dj_cue_mode()];
    [self changeRoute:nil];
    if(dj_cue_master_pair()<masterPair.numberOfItems) [masterPair selectItemAtIndex:dj_cue_master_pair()];
    if(dj_cue_headphone_pair()<cuePair.numberOfItems) [cuePair selectItemAtIndex:dj_cue_headphone_pair()];
    status.stringValue=!dj_output_running() || [devices[output.indexOfSelectedItem][1] unsignedIntValue]!=dj_output_device()?@"Output disconnected. Choose another device and apply routing.":
        dj_cue_mode()==0?@"Stereo master active. Select a splitter or separate pairs to hear the cue bus.":
        dj_cue_mode()==1?@"DJ splitter active. Left carries the master and right carries headphones.":@"Independent stereo master and headphone outputs active.";
    recorders=interfaces(YES);
    populateDevices(vinylInput,recorders,dj_dvs_device());
    [self vinylSource:nil];
    for(int d=0;d<4;d++) {
        if(dj_dvs_source(d)+1<vinylPair[d].numberOfItems) [vinylPair[d] selectItemAtIndex:dj_dvs_source(d)+1];
        int frequency=abs(dj_dvs_hz(d));
        [carrier[d] selectItemAtIndex:frequency==1200?1:frequency==2000?2:0];
        reverseInput[d].state=dj_dvs_hz(d)<0;
    }
    [self updateMonitors];
    [self refreshMapping];
}
- (void)refreshMapping {
    mapping.stringValue=dj_mapping((int)target.indexOfSelectedItem);
    learnButton.title=dj_learning()<0?@"Learn":@"Cancel";
    learnButton.enabled=applyPreset.enabled=undoPreset.enabled=lamps.enabled=dj_midi_id()!=nil;
    forgetButton.enabled=learnButton.enabled && dj_learning()<0 && ![mapping.stringValue isEqual:@"Unassigned"];
}
- (void)connect:(NSPopUpButton *)p {
    NSInteger i=p.indexOfSelectedItem;
    if (!dj_connect(i>0?inputs[i-1]:nil)) message(@"Couldn’t open the MIDI input. Reconnect it and refresh.");
    [self refresh];
}
- (void)pick:(id)sender { dj_learn(-1); [self refreshMapping]; }
- (void)learn:(id)sender { dj_learn(dj_learning()<0?(int)target.indexOfSelectedItem:-1); [self refreshMapping]; }
- (void)forget:(id)sender { dj_forget((int)target.indexOfSelectedItem); [self refreshMapping]; }
- (void)chooseLayout:(NSPopUpButton *)button { dj_set_layout((int)button.indexOfSelectedItem); }
- (void)buildKeys:(NSView *)v {
    label(v,@"Performance keys",26,12,300,20);
    layout=[self menu:v x:449 y:6 w:264 action:@selector(chooseLayout:)];
    [layout addItemsWithTitles:@[@"Standard · DJ Pro",@"Play · Laptop mixer",@"Classic · Sanguine"]];
    label(v,@"Standard layout  ·  Left deck / right deck  ·  US key positions  ·  ⌘ or Control  ·  ⌥ Option  ·  ⇧ Shift",26,51,690,13);
    NSArray *rows=@[
        @"Standard · ⌥ + switches to Play",@"Space|Start or pause both decks together",@"W / S|Play or pause one deck",@"Q / A|Reverse direction",
        @"⇧ ← / →   or   ⌘ ← / →|Load selection",@"⌘ ⇧ ← / →|Copy the other deck, including its position",@"⌥ ⇧ ← / →|Eject",
        @"⌥ W / S   ·   ⌥ Q / A|Load next or previous track",@"⌥ E / D   ·   ⌥ R / F|Seek back or forward five seconds",
        @"T / G   ·   Y / H|Hold to bend pitch down or up",@"E / D   ·   R / F|Decrease or increase pitch",@"U / J|Hold to reverse temporarily (censor)",
        @"F5 / F10|Toggle key lock. Some Macs require Fn.",
        @"Cues and loops",@"1–5 / 6–0|Set or trigger a cue",@"⌘ ⇧ + number|Clear cue",@"⌥ ` / ⌥ −|Set the next free cue",
        @"I / K|Set temporary cue. ⇧ I always sets the right cue.",
        @"\\   ·   ⇧ \\|Record or stop a cue and censor sequence, then replay it",
        @"[ / ’|Toggle loop",@"⌥ 1–5 / ⌥ 6–0|Auto loop for 1, 2, 4, 8 or 16 beats",@"⌘ ⌥ + number|Hold for loop roll",
        @"⌥ [ / ⌥ ’|Return to saved loop",@"O / K|Loop in. K edits an active or selected loop. ⇧ K always works.",
        @"P / L|Loop out",@"⌥ O / L   ·   ⌥ P / ;|Select next or previous loop slot",
        @"Soundboard",@"Z X C V B N M ,|Trigger samples 1–8",@"⌥ + sample key   ·   period|Stop a sample or stop all samples",
        @"⌘ ⌥ + sample key|Load selected library file into a pad",
        @"Library and recording",@"↑ ↓   ·   ⌘ ⇧ ↑ ↓|Browse tracks or crates",@"Tab|Switch focus between tracks and crates",
        @"⌘ F   ·   /|Search. Escape leaves the search field.",@"⌘ R   ·   ⌘ O|Reveal in Finder or open in default player",
        @"⌘ L   ·   ⌘ Z|Locate last load (repeat for other deck) or undo last load",
        @"⌘ A   ·   ⌘ P|Select all visible tracks or add to Prepare",
        @"⌘ Delete   ·   ⌥ Delete|Remove from crate or library for this session",
        @"⌘ ⇧ Delete|Move selected local files to Trash after confirmation",
        @"+ −   ·   ⌘ + −|Zoom waveforms or resize library text",
        @"⌘ N|Start or stop mix recording",@"⌥ Space   ·   ⌥ ↑ ↓|Choose a beat grid, then double or halve BPM",
        @"Escape|Ask to quit",
        @"Play · ⌥ + switches to Standard",@"Space / Return   ·   ⇧ Space|Play left / right, or both together. ⌥ returns to cue.",
        @"Q W / O P|Bend down and up. Hold ⌥ to adjust tempo.",
        @"T / Y|Sync. Add ⌥ to unsync.",@"⌥ 1 2 3 / 6 7 8|Toggle, halve or double loop length",
        @"A S D / K L ;|Raise low, mid or high EQ. Add ⌥ to reset.",
        @"Z X C / , . slash|Lower low, mid or high EQ. Add ⌥ to kill.",
        @"F V / J M|Raise or lower filter. ⌥ F / J resets.",
        @"G B / H N|Raise or lower level. ⌥ G / H resets.",
        @"[ ] backslash   ·   ← →|Cut to left, center or right, or slide the crossfader",
        @"Grave accent   ·   Tab|Toggle platter view or expand the library",
        @"Classic layout",@"Space / ⇧ Space|Play or pause",@"C / M   ·   S / L|Cue or sync",@"F1–F8   ·   Escape|Trigger pads or stop all pads"
    ];
    NSScrollView *scroll=[[NSScrollView alloc] initWithFrame:NSMakeRect(23,84,694,412)];
    scroll.hasVerticalScroller=YES;
    scroll.drawsBackground=NO;
    StudioView *doc=[[StudioView alloc] initWithFrame:NSMakeRect(0,0,675,rows.count*29+10)];
    int y=2;
    for (NSString *row in rows) {
        NSArray *parts=[row componentsSeparatedByString:@"|"];
        if(parts.count==1) label(doc,row,3,y,600,16);
        else {
            label(doc,parts[0],4,y,218,13).font=[NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightMedium];
            label(doc,parts[1],225,y,450,13);
        }
        y+=29;
    }
    scroll.documentView=doc;
    [v addSubview:scroll];
}
@end

static int confirm(NSString *question,NSString *detail,NSString *action) {
    NSAlert *alert=[NSAlert new];
    alert.messageText=question;
    alert.informativeText=detail;
    [alert addButtonWithTitle:@"Cancel"];
    [alert addButtonWithTitle:action];
    return [alert runModal]==NSAlertSecondButtonReturn;
}
void dj_confirm_exit(void) {
    NSWindow *window=NSApp.mainWindow;
    if (confirm(@"Quit Sanguine?",dj_is_recording()?@"Your current recording and playback will stop.":@"Playback will stop.",@"Quit"))
        [window performClose:nil];
}
int dj_confirm_remove(int count,int mode) {
    if (mode==3) return confirm(@"Hide this crate until restart?",@"All tracks will stay in your library.",@"Hide");
    if (count<=0 || mode<0 || mode>2) return 0;
    NSString *action=mode==2?@"Move to Trash":@"Remove";
    NSString *what=mode==2?@"Move to Trash":mode?@"Remove from library":@"Remove from crate";
    return confirm([NSString stringWithFormat:@"%@ (%d selected)?",what,count],
        mode==2?@"This moves the original audio files on disk to the Mac Trash.":@"This affects this session only. Your files stay on disk.",action);
}
int dj_file_action(const char *path,int mode) {
    if (!path || *path!='/') return 0;
    NSURL *url=[NSURL fileURLWithPath:@(path)];
    BOOL folder=NO;
    if (![NSFileManager.defaultManager fileExistsAtPath:url.path isDirectory:&folder] || folder) return 0;
    if (mode==0) { [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[url]]; return 1; }
    if (![@[@"mp3",@"wav",@"aif",@"aiff",@"flac",@"m4a",@"aac",@"ogg",@"opus",@"caf",@"alac",@"mp4"] containsObject:url.pathExtension.lowercaseString]) return 0;
    if (mode==1) return [NSWorkspace.sharedWorkspace openURL:url];
    return mode==2 && [NSFileManager.defaultManager trashItemAtURL:url resultingItemURL:nil error:nil];
}
