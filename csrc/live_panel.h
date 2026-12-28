#import "live_api.h"
#import "live_osc.h"

@interface SGLiveView : NSView @end
@implementation SGLiveView
- (BOOL)isFlipped {return YES;}
@end

@interface SGLivePanel : NSObject<NSWindowDelegate> {
    NSArray<NSString *> *names;
    NSPanel *panel;
    NSTimer *timer;
    NSButton *play,*sendOSC;
    NSPopUpButton *clock;
    NSStepper *tempo;
    NSTextField *tempoText,*status,*address,*port,*oscStatus,*hint;
    NSTextField *marker[LiveSteps], *clipName[LiveLayers];
    NSButton *active[LiveLayers], *load[LiveLayers], *reset[LiveLayers];
    NSSlider *volume[LiveLayers];
    NSPopUpButton *length[LiveLayers];
    NSSegmentedControl *grid[LiveLayers];
    BOOL requested;
    int sock, lastStep;
}
- (void)show;
@end

@implementation SGLivePanel
- (NSTextField *)label:(NSString *)text frame:(NSRect)frame {
    NSTextField *v=[NSTextField labelWithString:text];
    v.frame=frame;
    v.lineBreakMode=NSLineBreakByTruncatingTail;
    [panel.contentView addSubview:v];
    return v;
}
- (NSButton *)button:(NSString *)title action:(SEL)action frame:(NSRect)frame {
    NSButton *v=[NSButton buttonWithTitle:title target:self action:action];
    v.frame=frame;
    [panel.contentView addSubview:v];
    return v;
}
- (void)build {
    sock=-1;lastStep=-1;
    dj_live_init();
    panel=[[NSPanel alloc] initWithContentRect:NSMakeRect(0,0,850,540)
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskNonactivatingPanel
        backing:NSBackingStoreBuffered defer:NO];
    panel.title=@"Sanguine  ·  Live Looper";
    panel.floatingPanel=YES;
    panel.becomesKeyOnlyIfNeeded=YES;
    panel.releasedWhenClosed=NO;
    panel.collectionBehavior=NSWindowCollectionBehaviorFullScreenAuxiliary;
    panel.delegate=self;
    panel.contentView=[[SGLiveView alloc] initWithFrame:panel.contentView.bounds];
    [panel center];

    play=[self button:@"Play loops" action:@selector(transport:) frame:NSMakeRect(14,12,112,34)];
    clock=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(132,13,146,30) pullsDown:NO];
    [clock addItemsWithTitles:@[@"Auto sync",@"Manual BPM",@"Deck 1",@"Deck 2",@"Deck 3",@"Deck 4"]];
    clock.target=self;clock.action=@selector(transport:);
    clock.toolTip=@"Auto follows a playing deck or uses the manual tempo. A pinned deck waits for playback.";
    [panel.contentView addSubview:clock];
    tempoText=[self label:@"120 BPM" frame:NSMakeRect(290,21,70,22)];
    tempo=[[NSStepper alloc] initWithFrame:NSMakeRect(355,14,20,30)];
    tempo.minValue=40;tempo.maxValue=240;tempo.intValue=120;
    tempo.target=self;tempo.action=@selector(transport:);
    [tempo setAccessibilityLabel:@"Manual tempo"];
    [panel.contentView addSubview:tempo];
    status=[self label:@"" frame:NSMakeRect(392,21,442,24)];
    status.font=[NSFont monospacedDigitSystemFontOfSize:13 weight:NSFontWeightMedium];
    status.alignment=NSTextAlignmentRight;

    [self label:@"Layers" frame:NSMakeRect(19,60,94,20)];
    [self label:@"Volume" frame:NSMakeRect(123,60,80,20)];
    [self label:@"Local loop" frame:NSMakeRect(704,60,128,20)];
    NSMutableArray *labels=[NSMutableArray array];
    for (int j=0;j<LiveSteps;j++) {
        [labels addObject:j%4?@[@"",@"e",@"+",@"a"][j%4]:@(j/4+1).stringValue];
        marker[j]=[self label:j%4?@"·":@"◆" frame:NSMakeRect(232+29*j,59,29,21)];
        marker[j].alignment=NSTextAlignmentCenter;
        marker[j].textColor=NSColor.secondaryLabelColor;
    }
    names=@[@"Kick",@"Snare",@"Closed hat",@"Open hat",@"Shaker",@"Clap",@"Rim",@"Tom"];
    for (int i=0;i<LiveLayers;i++) {
        int y=85+i*38;
        active[i]=[NSButton checkboxWithTitle:names[i] target:self action:@selector(layer:)];
        active[i].frame=NSMakeRect(18,y+4,103,25);
        active[i].state=i<3;
        volume[i]=[NSSlider sliderWithValue:65 minValue:0 maxValue:100 target:self action:@selector(layer:)];
        volume[i].continuous=YES;
        volume[i].frame=NSMakeRect(122,y+3,101,24);
        [volume[i] setAccessibilityLabel:[names[i] stringByAppendingString:@" level"]];
        grid[i]=[NSSegmentedControl segmentedControlWithLabels:labels
            trackingMode:NSSegmentSwitchTrackingSelectAny target:self action:@selector(layer:)];
        grid[i].selectedSegmentBezelColor=NSColor.systemBlueColor;
        grid[i].segmentDistribution=NSSegmentDistributionFillEqually;
        grid[i].frame=NSMakeRect(236,y,454,32);
        [grid[i] setAccessibilityLabel:[names[i] stringByAppendingString:@" rhythm"]];
        for (int j=0;j<LiveSteps;j++) [grid[i] setSelected:(dj_live_default(i)>>j)&1 forSegment:j];
        clipName[i]=[self label:@"" frame:NSMakeRect(240,y+7,295,24)];
        length[i]=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(544,y,146,32) pullsDown:NO];
        [length[i] addItemsWithTitles:@[@"1 beat",@"2 beats",@"4 beats",@"8 beats",@"16 beats",@"32 beats"]];
        [length[i] selectItemAtIndex:2];
        length[i].target=self;length[i].action=@selector(layer:);
        load[i]=[self button:@"Load…" action:@selector(import:) frame:NSMakeRect(700,y,71,32)];
        reset[i]=[self button:@"Kit" action:@selector(restore:) frame:NSMakeRect(776,y,58,32)];
        reset[i].toolTip=@"Restore this layer’s built-in instrument and rhythm.";
        clipName[i].hidden=length[i].hidden=YES;
        reset[i].enabled=NO;
        load[i].tag=reset[i].tag=i;
        for (NSControl *control in @[active[i],volume[i],grid[i],length[i]]) {
            control.tag=i;
            [panel.contentView addSubview:control];
        }
    }
    hint=[self label:@"Click steps to edit the groove. Load a loop up to 30 seconds, then choose its beat count. Speed changes pitch."
               frame:NSMakeRect(19,396,814,23)];
    NSBox *line=[[NSBox alloc] initWithFrame:NSMakeRect(19,425,812,1)];
    line.boxType=NSBoxSeparator;
    [panel.contentView addSubview:line];
    sendOSC=[NSButton checkboxWithTitle:@"Send OSC" target:self action:@selector(osc:)];
    sendOSC.frame=NSMakeRect(18,443,108,25);
    [panel.contentView addSubview:sendOSC];
    address=[NSTextField textFieldWithString:@"127.0.0.1"];
    address.frame=NSMakeRect(132,442,155,24);
    [address setAccessibilityLabel:@"OSC receiver IPv4 address"];
    [panel.contentView addSubview:address];
    [self label:@"UDP port" frame:NSMakeRect(299,446,64,20)];
    port=[NSTextField textFieldWithString:@"9000"];
    port.frame=NSMakeRect(364,442,73,24);
    [port setAccessibilityLabel:@"OSC port"];
    [panel.contentView addSubview:port];
    oscStatus=[self label:@"Off" frame:NSMakeRect(452,445,380,23)];
    [self label:@"Lighting & visuals   /sanguine/   bpm · beat · phase · deck · crossfader · level · looper · section"
          frame:NSMakeRect(19,480,815,24)];
    [self label:@"Closing this window keeps playback and OSC running. Use Stop loops and uncheck Send OSC to end them."
          frame:NSMakeRect(19,506,815,24)];
}
- (void)transport:(NSControl *)sender {
    if (sender==play) requested=!requested;
    int source=(int)clock.indexOfSelectedItem-1;
    tempo.enabled=source<=0;
    tempoText.stringValue=[NSString stringWithFormat:@"%d BPM",tempo.intValue];
    play.title=requested?@"Stop loops":@"Play loops";
    dj_live_transport(requested,source,tempo.intValue);
}
- (void)layer:(NSControl *)sender {
    NSInteger i=sender.tag;
    int mask=0;
    for (int j=0;j<LiveSteps;j++) if ([grid[i] isSelectedForSegment:j]) mask|=1<<j;
    dj_live_layer((int)i,active[i].state==NSControlStateValueOn,volume[i].intValue,
                  mask,1<<length[i].indexOfSelectedItem);
}
- (void)restore:(NSButton *)sender {
    int i=(int)sender.tag;
    dj_live_replace(i,NULL);
    active[i].title=names[i];
    [volume[i] setAccessibilityLabel:[names[i] stringByAppendingString:@" level"]];
    grid[i].hidden=NO;
    clipName[i].hidden=length[i].hidden=YES;
    reset[i].enabled=NO;
    hint.stringValue=@"Built-in instrument restored. Your step pattern is still here.";
}
- (void)import:(NSButton *)sender {
    int i=(int)sender.tag;
    NSOpenPanel *picker=[NSOpenPanel openPanel];
    picker.title=@"Select a local audio loop up to 30 seconds";
    picker.allowsMultipleSelection=NO;
    [picker beginSheetModalForWindow:panel completionHandler:^(NSModalResponse result){
        if (result!=NSModalResponseOK || !picker.URL.isFileURL) return;
        NSURL *url=picker.URL;
        sender.enabled=self->reset[i].enabled=NO;
        sender.title=@"…";
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{
            LiveClip *clip=dj_live_decode(url.fileSystemRepresentation);
            dispatch_async(dispatch_get_main_queue(),^{
                sender.enabled=YES;
                sender.title=@"Load…";
                if (clip) {
                    dj_live_replace(i,clip);
                    self->active[i].title=[NSString stringWithFormat:@"Loop %d",i+1];
                    [self->volume[i] setAccessibilityLabel:[url.lastPathComponent stringByAppendingString:@" level"]];
                    self->clipName[i].stringValue=url.lastPathComponent;
                    self->clipName[i].toolTip=url.lastPathComponent;
                    self->grid[i].hidden=YES;
                    self->clipName[i].hidden=self->length[i].hidden=NO;
                    self->active[i].state=NSControlStateValueOn;
                    [self layer:sender];
                    self->hint.stringValue=@"Set the number of beats in the whole file. A shorter beat count plays it faster and higher.";
                } else self->hint.stringValue=@"Couldn’t load that loop. Choose a supported audio file up to 30 seconds. The previous sound is unchanged.";
                self->reset[i].enabled=self->grid[i].hidden;
            });
        });
    }];
}
- (void)osc:(NSButton *)sender {
    if (sock>=0) {close(sock);sock=-1;}
    oscStatus.stringValue=@"Off";
    if (sender.state==NSControlStateValueOn) {
        if (matches(port.stringValue,@"^[0-9]{1,5}$"))
            sock=live_osc_open(address.stringValue.UTF8String,port.intValue);
        if (sock<0) {
            sender.state=NSControlStateValueOff;
            oscStatus.stringValue=@"Check receiver IPv4 and port (1–65535).";
        }
    }
    address.enabled=port.enabled=sock<0;
}
- (void)refresh {
    LiveSnapshot s;
    dj_live_snapshot(&s);
    if (sock>=0) {
        BOOL sent=live_osc_send(sock,s);
        oscStatus.stringValue=sent?@"Sending  ·  30 Hz":@"Send failed. Check the receiver.";
    }
    if (!panel.visible) return;
    if (s.step!=lastStep) {
        if (lastStep>=0) {
            marker[lastStep].stringValue=lastStep%4?@"·":@"◆";
            marker[lastStep].textColor=NSColor.secondaryLabelColor;
        }
        if (s.step>=0) {
            marker[s.step].stringValue=@"▼";
            marker[s.step].textColor=NSColor.controlAccentColor;
        }
        lastStep=s.step;
    }
    NSString *state=!requested?@"Stopped":s.running?@"Playing":@"Waiting for beat";
    NSString *source=s.source?[NSString stringWithFormat:@"Deck %d",s.source]:@"Manual";
    status.stringValue=s.step<0?(requested?@"Waiting for deck playback":@"Stopped"):
        [NSString stringWithFormat:@"%@   ·   %@   ·   %.1f BPM   ·   Beat %d",state,source,s.bpm,1+s.step/4];
}
- (void)show {
    if (!panel) [self build];
    [panel orderFront:nil];
    [self refresh];
    if (!timer) {
        timer=[NSTimer timerWithTimeInterval:1./30 repeats:YES block:^(NSTimer *t){[self refresh];}];
        [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
    }
}
- (void)windowWillClose:(NSNotification *)notification {
    if (sock<0) {[timer invalidate];timer=nil;}
}
@end

void dj_open_live(void) {
    static SGLivePanel *controller;
    if (!controller) controller=[SGLivePanel new];
    [controller show];
}
