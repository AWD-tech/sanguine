// Native performance panel. It stays beside the mixer and never owns playback.
#import "fx_api.h"
#import "stems.h"
#import "stem_queue_panel.h"
extern int dj_dvs_source(int);
extern int dj_last_deck(void);

static NSString *fxPreference(void) {
    NSString *dir=[@(getenv("HOME")) stringByAppendingPathComponent:@"Library/Application Support/Sanguine"];
    [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    return [dir stringByAppendingPathComponent:@"Performance.plist"];
}

void dj_fx_init(void) {
    NSDictionary *p=[NSDictionary dictionaryWithContentsOfFile:fxPreference()];
    dj_fx_auto_stems([p[@"PrepareStems"] boolValue]);
    dj_stem_set_quality([p[@"StemQuality"] intValue]);
}

@interface DJFXView : NSView @end
@implementation DJFXView
- (BOOL)isFlipped { return YES; }
@end

@interface DJFXPanel : NSObject<NSWindowDelegate> {
    NSPanel *panel;
    NSTimer *timer;
    NSSegmentedControl *decks,*types,*scope,*division,*quality;
    NSSlider *mix,*feedback;
    NSButton *bypass,*reset,*sync,*prepare,*autoPrepare;
    NSPopUpButton *reference;
    NSStepper *step;
    NSTextField *title,*tempo,*wetText,*feedbackText,*key,*hint,*stemState,*qualityHint;
}
- (void)show;
@end

@implementation DJFXPanel
- (NSTextField *)label:(NSString *)text x:(int)x y:(int)y w:(int)width bold:(BOOL)bold {
    NSTextField *v=[NSTextField labelWithString:text];
    v.frame=NSMakeRect(x,y,width,24);
    v.font=[NSFont systemFontOfSize:bold?15:13 weight:bold?NSFontWeightSemibold:NSFontWeightRegular];
    v.lineBreakMode=NSLineBreakByTruncatingTail;
    [panel.contentView addSubview:v];
    return v;
}
- (NSButton *)button:(NSString *)label x:(int)x y:(int)y w:(int)width {
    NSButton *v=[NSButton buttonWithTitle:label target:self action:@selector(change:)];
    v.frame=NSMakeRect(x,y,width,32);
    [panel.contentView addSubview:v];
    return v;
}
- (NSSegmentedControl *)segments:(NSArray *)items x:(int)x y:(int)y w:(int)width {
    NSSegmentedControl *v=[NSSegmentedControl segmentedControlWithLabels:items
        trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(change:)];
    v.frame=NSMakeRect(x,y,width,30);
    v.segmentDistribution=NSSegmentDistributionFillEqually;
    [panel.contentView addSubview:v];
    return v;
}
- (NSSlider *)slider:(int)y max:(int)max {
    NSSlider *v=[NSSlider sliderWithValue:0 minValue:0 maxValue:max target:self action:@selector(change:)];
    v.frame=NSMakeRect(142,y,392,24);
    v.continuous=YES;
    [panel.contentView addSubview:v];
    return v;
}
- (void)line:(int)y {
    NSBox *line=[NSBox new];
    line.boxType=NSBoxSeparator;
    line.frame=NSMakeRect(24,y,586,1);
    [panel.contentView addSubview:line];
}
- (void)build {
    NSRect frame=NSMakeRect(0,0,634,600);
    panel=[[NSPanel alloc] initWithContentRect:frame
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskNonactivatingPanel
        backing:NSBackingStoreBuffered defer:NO];
    panel.title=@"Sanguine · FX + Key";
    panel.delegate=self;
    panel.floatingPanel=YES;
    panel.collectionBehavior=NSWindowCollectionBehaviorFullScreenAuxiliary;
    panel.becomesKeyOnlyIfNeeded=YES;
    panel.releasedWhenClosed=NO;
    panel.contentView=[[DJFXView alloc] initWithFrame:frame];
    decks=[self segments:@[@"Deck 1",@"Deck 2",@"Deck 3",@"Deck 4"] x:22 y:14 w:590];
    title=[self label:@"" x:24 y:55 w:433 bold:YES];
    tempo=[self label:@"" x:467 y:56 w:143 bold:NO];
    tempo.alignment=NSTextAlignmentRight;
    [self line:85];
    [self label:@"Effect" x:24 y:105 w:104 bold:YES];
    types=[self segments:@[@"Off",@"Echo",@"Delay",@"Reverb",@"Flanger"] x:140 y:98 w:473];
    [self label:@"Apply to" x:24 y:144 w:104 bold:NO];
    scope=[self segments:@[@"Full mix",@"Vocal",@"Melody",@"Bass",@"Drums"] x:140 y:137 w:473];
    [self label:@"Beats" x:24 y:182 w:103 bold:NO];
    division=[self segments:@[@"1/16",@"1/8",@"1/4",@"1/2",@"1",@"2"] x:140 y:175 w:473];
    [self label:@"Dry / wet" x:24 y:220 w:106 bold:NO];
    mix=[self slider:215 max:100];
    [mix setAccessibilityLabel:@"Dry / wet"];
    wetText=[self label:@"" x:543 y:220 w:66 bold:NO];
    wetText.alignment=NSTextAlignmentRight;
    [self label:@"Feedback" x:24 y:255 w:107 bold:NO];
    feedback=[self slider:250 max:90];
    [feedback setAccessibilityLabel:@"Effect feedback"];
    feedbackText=[self label:@"" x:543 y:255 w:66 bold:NO];
    feedbackText.alignment=NSTextAlignmentRight;
    bypass=[self button:@"Bypass" x:21 y:282 w:111];
    hint=[self label:@"" x:148 y:290 w:464 bold:NO];
    [self line:325];
    [self label:@"Musical key" x:24 y:347 w:117 bold:YES];
    key=[self label:@"" x:148 y:349 w:117 bold:NO];
    key.font=[NSFont monospacedDigitSystemFontOfSize:13 weight:NSFontWeightSemibold];
    step=[NSStepper new];
    step.frame=NSMakeRect(260,340,24,32);
    step.minValue=-12; step.maxValue=12;step.valueWraps=NO;
    step.target=self; step.action=@selector(change:);
    [step setAccessibilityLabel:@"Semitones"];
    [panel.contentView addSubview:step];
    reset=[self button:@"Reset" x:291 y:340 w:84];
    sync=[self button:@"Key Sync to" x:383 y:340 w:116];
    reference=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(502,341,111,30) pullsDown:NO];
    [reference addItemsWithTitles:@[@"Deck 1",@"Deck 2",@"Deck 3",@"Deck 4"]];
    reference.autoenablesItems=NO;
    reference.target=self; reference.action=@selector(change:);
    [panel.contentView addSubview:reference];
    [self label:@"Key Sync matches Camelot numbers, keeping the original major or minor mode."
              x:24 y:381 w:590 bold:NO];
    [self line:410];
    [self label:@"Stems" x:24 y:433 w:100 bold:YES];
    prepare=[self button:@"Prepare" x:136 y:424 w:113];
    stemState=[self label:@"" x:258 y:433 w:353 bold:NO];
    autoPrepare=[NSButton checkboxWithTitle:@"Prepare stems automatically when loading local tracks"
        target:self action:@selector(change:)];
    autoPrepare.frame=NSMakeRect(22,462,590,25);
    [panel.contentView addSubview:autoPrepare];
    [self label:@"Separation" x:24 y:503 w:106 bold:NO];
    quality=[self segments:@[@"Standard",@"High Quality",@"HTDemucs FT"] x:140 y:496 w:473];
    [quality setAccessibilityLabel:@"Stem separation quality"];
    [quality setEnabled:dj_stem_ft_supported() forSegment:STEM_FINE_TUNED];
    [quality setToolTip:@"Four specialist models. Requires macOS 15 or later and 2 GB free for setup." forSegment:STEM_FINE_TUNED];
    qualityHint=[self label:@"" x:24 y:538 w:590 bold:NO];
    [self label:@"Applies to future preparations. Reload prepared tracks to change quality. 8 min limit."
        x:24 y:562 w:590 bold:NO];
    [panel center];
}
- (void)refresh {
    int di=(int)decks.selectedSegment;
    FXSnapshot s;
    dj_fx_snapshot(di,&s);
    FXSettings f=s.settings;
    title.stringValue=s.loaded ? ([NSString stringWithUTF8String:s.title] ?: @"Loaded track") : @"Load a track on this deck";
    tempo.stringValue=s.loaded && s.bpm>0 ? [NSString stringWithFormat:@"%.1f BPM",s.bpm] : @"";
    types.enabled=mix.enabled=feedback.enabled=s.loaded;
    scope.enabled=s.loaded && s.status==100;
    division.enabled=s.loaded && f.type!=FX_REVERB;
    types.selectedSegment=f.type;
    scope.selectedSegment=f.scope;
    division.selectedSegment=f.division;
    mix.intValue=f.mix;
    feedback.intValue=f.feedback;
    wetText.stringValue=[NSString stringWithFormat:@"%d%%",f.mix];
    feedbackText.stringValue=[NSString stringWithFormat:@"%d%%",f.feedback];
    bypass.enabled=s.loaded && f.type;
    bypass.title=f.bypass?@"Resume":@"Bypass";
    BOOL dvs=dj_dvs_source(di)>=0;
    hint.stringValue=dvs ? @"Timecode controls playback pitch. Key shifting is paused." :
        f.bypass ? @"Effect bypassed. Resume to bring it back." :
        !s.loaded ? @"Settings apply to the selected deck." :
        s.status!=100 ? @"Prepare stems to apply an effect to one part." :
        f.scope ? @"Only the selected part goes through the effect." :
        @"Choose a part above to apply the effect to that stem.";
    NSString *camelot=s.key?[NSString stringWithFormat:@"%d%c",s.key,s.major?'B':'A']:@"—";
    key.stringValue=[NSString stringWithFormat:@"%@   %+d st",sgDisplayKey(camelot),f.semitones];
    step.enabled=s.loaded && !dvs;
    step.intValue=f.semitones;
    reset.enabled=s.loaded && f.semitones!=0;
    for (int i=0;i<4;i++) [reference itemAtIndex:i].enabled=i!=di;
    if (reference.indexOfSelectedItem==di) [reference selectItemAtIndex:di^1];
    FXSnapshot other;
    int ref=(int)reference.indexOfSelectedItem;
    dj_fx_snapshot(ref,&other);
    sync.enabled=!dvs && s.key && other.key && dj_dvs_source(ref)<0;
    sync.toolTip=sync.enabled ? @"Shift by the nearest compatible interval." : @"Choose another loaded deck with a detected key.";
    prepare.enabled=s.loaded && s.status<=0 && s.status!=STEM_LENGTH && s.status!=STEM_UNSUPPORTED;
    prepare.title=s.status<0 ? @"Retry" : @"Prepare";
    autoPrepare.state=dj_fx_auto_enabled()?NSControlStateValueOn:NSControlStateValueOff;
    quality.selectedSegment=dj_stem_quality();
    qualityHint.stringValue=quality.selectedSegment==STEM_FINE_TUNED ?
        @"Experimental · 411 MB on first use. Four specialist models. Allow extra time." :
        quality.selectedSegment==STEM_ENHANCED ?
        @"Two passes with different timing to reduce bleed. Uses the 79 MB model." :
        @"One pass · 79 MB on first use. Saved local stems share a 2 GB cache.";
    switch(s.status) {
        case 100: stemState.stringValue=[NSString stringWithFormat:@"Ready · %@ · %@",stemQualityName(s.stem_quality),
                         s.cached?@"Saved locally":@"In memory"];break;
        case STEM_FETCHING: stemState.stringValue=@"Downloading model…";break;
        case STEM_STARTING: stemState.stringValue=@"Checking cache and preparing…";break;
        case STEM_QUEUED: stemState.stringValue=@"Queued";break;
        case 0: stemState.stringValue=s.loaded?@"Ready to prepare":@"No track loaded";break;
        default: stemState.stringValue=s.status<0 ? stemFailure(s.status) :
             [NSString stringWithFormat:@"Separating · %d%%",s.status];
    }
}
- (void)change:(NSControl *)control {
    int di=(int)decks.selectedSegment;
    if (control==types) dj_fx_set(di,FX_TYPE,(int)types.selectedSegment);
    else if (control==scope) dj_fx_set(di,FX_SCOPE,(int)scope.selectedSegment);
    else if (control==division) dj_fx_set(di,FX_DIVISION,(int)division.selectedSegment);
    else if (control==mix) dj_fx_set(di,FX_MIX,mix.intValue);
    else if (control==feedback) dj_fx_set(di,FX_FEEDBACK,feedback.intValue);
    else if (control==bypass) dj_fx_set(di,FX_BYPASS,!dj_fx_get(di,FX_BYPASS));
    else if (control==step) dj_fx_set(di,FX_SEMITONES,step.intValue);
    else if (control==reset) dj_fx_set(di,FX_SEMITONES,0);
    else if (control==sync) dj_fx_set(di,FX_SYNC,(int)reference.indexOfSelectedItem);
    else if (control==prepare) dj_stem_action(di,0);
    else if (control==autoPrepare || control==quality) {
        dj_fx_auto_stems(autoPrepare.state==NSControlStateValueOn);
        dj_stem_set_quality((int)quality.selectedSegment);
        [@{@"PrepareStems":@(dj_fx_auto_enabled()),@"StemQuality":@(dj_stem_quality())}
            writeToFile:fxPreference() atomically:YES];
    }
    [self refresh];
}
- (void)show {
    if (!panel) [self build];
    if (!panel.visible) {
        int last=dj_last_deck();
        decks.selectedSegment=(unsigned)last<4?last:0;
        [reference selectItemAtIndex:decks.selectedSegment^1];
    }
    [self refresh];
    [panel orderFront:nil];
    if (!timer) timer=[NSTimer scheduledTimerWithTimeInterval:.25 repeats:YES block:^(NSTimer *t){ [self refresh]; }];
}
- (void)windowWillClose:(NSNotification *)note {
    [timer invalidate];
    timer=nil;
}
@end

void dj_show_fx(void) {
    static DJFXPanel *fx;
    if(!fx) fx=[DJFXPanel new];
    [fx show];
}
