// Included by mac_app.m, alongside the native FX window.
#import "mix_queue.h"
extern int dj_deck_base(void);

@interface DJMixPanel : NSObject<NSWindowDelegate,NSTableViewDataSource> {
    NSPanel *panel;
    NSTimer *timer;
    NSSegmentedControl *pair,*effect;
    NSPopUpButton *bars;
    NSButton *tempo,*go[2],*prep[2],*start,*remove,*clear,*stop;
    NSTextField *deckName[2],*notice,*queueTitle;
    NSProgressIndicator *progress;
    NSSlider *level[4][3];
    NSTableView *table;
    DJMixQueue *queue;
    NSInteger revision;
}
- (void)show;
@end

@implementation DJMixPanel
- (id)add:(NSView *)view x:(int)x y:(int)y w:(int)w h:(int)h {
    view.frame=NSMakeRect(x,y,w,h);
    [panel.contentView addSubview:view];
    return view;
}
- (NSTextField *)text:(NSString *)text x:(int)x y:(int)y w:(int)w bold:(BOOL)bold {
    NSTextField *v=[NSTextField labelWithString:text];
    if (bold) v.font=[NSFont systemFontOfSize:14 weight:NSFontWeightSemibold];
    v.lineBreakMode=NSLineBreakByTruncatingTail;
    return [self add:v x:x y:y w:w h:21];
}
- (NSButton *)button:(NSString *)title x:(int)x y:(int)y w:(int)w {
    NSButton *b=[NSButton buttonWithTitle:title target:self action:@selector(change:)];
    return [self add:b x:x y:y w:w h:32];
}
- (NSSegmentedControl *)segments:(NSArray *)values x:(int)x y:(int)y w:(int)w {
    NSSegmentedControl *v=[NSSegmentedControl segmentedControlWithLabels:values
        trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(change:)];
    v.segmentDistribution=NSSegmentDistributionFillEqually;
    return [self add:v x:x y:y w:w h:32];
}
- (void)build {
    NSRect rect=NSMakeRect(0,0,638,600);
    panel=[[NSPanel alloc] initWithContentRect:rect
         styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskNonactivatingPanel
         backing:NSBackingStoreBuffered defer:NO];
    panel.title=@"Sanguine · Mix";
    panel.delegate=self;
    panel.floatingPanel=YES;
    panel.releasedWhenClosed=NO;
    panel.becomesKeyOnlyIfNeeded=YES;
    panel.collectionBehavior=NSWindowCollectionBehaviorFullScreenAuxiliary;
    panel.contentView=[[DJFXView alloc] initWithFrame:rect];
    [panel center];
    queue=[DJMixQueue new];
    revision=-1;
    [self text:@"Stem mixer" x:22 y:21 w:145 bold:YES];
    pair=[self segments:@[@"Decks 1 + 2",@"Decks 3 + 4"] x:181 y:13 w:273];
    [self button:@"Reset levels" x:479 y:13 w:139].tag=40;
    for (int i=0;i<2;i++) {
        deckName[i]=[self text:@"" x:22+i*302 y:58 w:181 bold:NO];
        prep[i]=[self button:@"Prepare" x:207+i*302 y:50 w:109];
    }
    NSArray *labels=@[@"Vocals",@"Melody",@"Bass",@"Drums"];
    NSArray *cols=@[@"Left volume",@"Left  ↔  Right",@"Right volume"];
    for (int c=0;c<3;c++) {
        int x=110+c*173;
        [self text:cols[c] x:x y:89 w:159 bold:YES].alignment=NSTextAlignmentCenter;
        for (int r=0;r<4;r++) {
            int y=113+r*26;
            if (!c) [self text:labels[r] x:22 y:y+3 w:82 bold:NO];
            NSSlider *v=[NSSlider sliderWithValue:c==1?0:1 minValue:c==1?-1:0 maxValue:1
                                           target:self action:@selector(change:)];
            v.tag=10+3*r+c;
            v.continuous=YES;
            [v setAccessibilityLabel:[NSString stringWithFormat:@"%@ %@",labels[r],cols[c]]];
            level[r][c]=[self add:v x:x y:y w:159 h:23];
        }
    }
    [self text:@"Center keeps both stems open. Stem mutes and the main crossfader still apply."
        x:22 y:223 w:596 bold:NO];
    [self text:@"Crossfader FX" x:22 y:260 w:130 bold:YES];
    effect=[self segments:@[@"Off",@"Sweep",@"Echo",@"Dissolve"] x:155 y:252 w:463];
    bars=[NSPopUpButton new];
    [bars addItemsWithTitles:@[@"1 bar",@"2 bars",@"4 bars",@"8 bars",@"16 bars",@"32 bars"]];
    [bars selectItemAtIndex:2];
    [self add:bars x:19 y:291 w:101 h:31];
    tempo=[NSButton checkboxWithTitle:@"Blend tempo" target:nil action:nil];
    tempo.state=NSControlStateValueOn;
    tempo.toolTip=@"Match the beat and glide to the incoming tempo when the BPMs are compatible.";
    [self add:tempo x:130 y:291 w:125 h:30];
    go[0]=[self button:@"" x:259 y:290 w:111];
    go[1]=[self button:@"" x:373 y:290 w:111];
    stop=[self button:@"Take over" x:491 y:290 w:127];
    stop.toolTip=@"Stop automation and keep the current playback, tempo and crossfader position.";
    progress=[NSProgressIndicator new];
    progress.indeterminate=NO;
    progress.maxValue=1;
    [self add:progress x:22 y:327 w:594 h:9];
    notice=[self text:@"" x:22 y:343 w:595 bold:NO];
    queueTitle=[self text:@"Automix" x:22 y:381 w:164 bold:YES];
    [self button:@"Add files…" x:187 y:373 w:109].tag=41;
    remove=[self button:@"Remove" x:299 y:373 w:95];
    clear=[self button:@"Clear" x:397 y:373 w:71];
    start=[self button:@"Start queue" x:471 y:373 w:147];
    NSScrollView *scroll=[NSScrollView new];
    scroll.hasVerticalScroller=YES;
    scroll.borderType=NSBezelBorder;
    table=[NSTableView new];
    table.usesAlternatingRowBackgroundColors=YES;
    table.headerView=nil;
    table.rowHeight=23;
    NSTableColumn *column=[[NSTableColumn alloc] initWithIdentifier:@"Track"];
    column.width=562;
    column.editable=NO;
    [table addTableColumn:column];
    table.dataSource=self;
    scroll.documentView=table;
    [self add:scroll x:22 y:412 w:594 h:142];
    [self text:@"Automix replaces idle decks in this pair. It keeps running with this window closed."
        x:22 y:565 w:596 bold:NO];
}
- (NSInteger)numberOfRowsInTableView:(NSTableView *)view { return mixQueue.count; }
- (id)tableView:(NSTableView *)view objectValueForTableColumn:(NSTableColumn *)column row:(NSInteger)row {
    if ((NSUInteger)row>=mixQueue.count) return @"";
    NSDictionary *track=mixQueue[row];
    NSString *artist=track[@"artist"];
    return [NSString stringWithFormat:@"%ld   %@%@%@",row+1,track[@"title"],artist.length?@" · ":@"",artist];
}
- (void)refresh {
    MixStatus s;
    dj_mix_status(&s);
    int base=2*(int)pair.selectedSegment;
    [queue tick:&s bars:1<<bars.indexOfSelectedItem blend:tempo.state==NSControlStateValueOn];
    if (!panel.visible && !queue.running) { [timer invalidate]; timer=nil; }
    BOOL busy=s.fading||queue.running;
    pair.enabled=!busy;
    effect.selectedSegment=s.effect;
    stop.enabled=busy;
    start.enabled=!busy && mixQueue.count;
    remove.enabled=table.selectedRow>=0 && (!queue.running || table.selectedRow>0);
    clear.enabled=mixQueue.count && !queue.running;
    progress.doubleValue=s.progress;
    for (int i=0;i<2;i++) {
        MixDeck *d=&s.deck[base+i];
        NSString *title=d->loaded ? ([NSString stringWithUTF8String:d->title]?:@"Untitled") : @"Empty";
        deckName[i].stringValue=[NSString stringWithFormat:@"%d   %@",base+i+1,title];
        deckName[i].toolTip=title;
        prep[i].enabled=d->loaded && !d->loading && d->stems<=0;
        prep[i].title=d->stems==100 ? @"Ready" : d->stems>100 ? @"Waiting…" :
            d->stems>0 ? [NSString stringWithFormat:@"%d%%",d->stems] : d->stems<0 ? @"Retry" : @"Prepare";
        go[i].title=[NSString stringWithFormat:@"Mix %d → %d",base+i+1,base+2-i];
        go[i].enabled=!busy && d->playing && s.deck[base+1-i].loaded;
    }
    for (int r=0;r<4;r++) for (int c=0;c<3;c++) {
        NSSlider *v=level[r][c];
        v.enabled=c==1 ? (s.deck[base].stems==100 || s.deck[base+1].stems==100) :
                            s.deck[base+c/2].stems==100;
        v.floatValue=c==1 ? s.balance[base/2][r] : s.deck[base+c/2].level[r];
    }
    if (s.fading) notice.stringValue=[NSString stringWithFormat:@"Mixing %d → %d   ·   %@",
        s.side+1,(s.side^1)+1,s.blending?@"Blending tempo":@"Timed fade"];
    else notice.stringValue=queue.message?:@"Play a deck and load the other to mix, or add local songs to the queue.";
    if (mixRevision!=revision) {
        revision=mixRevision;
        queueTitle.stringValue=[NSString stringWithFormat:@"Automix · %lu",(unsigned long)mixQueue.count];
        [table reloadData];
    }
}
- (void)change:(NSControl *)sender {
    int base=2*(int)pair.selectedSegment;
    if (sender==start) {
        MixStatus s;
        dj_mix_status(&s);
        [queue start:base status:&s];
    } else if (sender==stop) {
        if (queue.running) [queue stop:@"Manual control. Playback continues."];
        else { dj_mix_stop(); queue.message=@"Manual control. Playback continues."; }
    } else if (sender==go[0] || sender==go[1]) {
        int ok=dj_mix_begin(base+(sender==go[1]),1<<bars.indexOfSelectedItem,tempo.state==NSControlStateValueOn,0);
        queue.message=ok ? nil : @"Check the other pair, loops, loading, reverse and vinyl control.";
    } else if (sender==effect) dj_mix_effect((int)effect.selectedSegment);
    else if (sender==prep[0] || sender==prep[1]) dj_stem_action(base+(sender==prep[1]),0);
    else if (sender.tag>=10 && sender.tag<22) {
        int slot=(int)sender.tag-10;
        dj_mix_levels(base,slot/3,slot%3,sender.floatValue);
        return;
    } else if (sender.tag==40) {
        for (int r=0;r<4;r++) for (int c=0;c<3;c++) dj_mix_levels(base,r,c,c==1?0:1);
    } else if (sender==remove && (NSUInteger)table.selectedRow<mixQueue.count && (!queue.running || table.selectedRow)) {
        [mixQueue removeObjectAtIndex:table.selectedRow];
        ++mixRevision;
    } else if (sender==clear && !queue.running) {
        [mixQueue removeAllObjects];
        ++mixRevision;
    } else if (sender.tag==41) {
        NSOpenPanel *picker=NSOpenPanel.openPanel;
        picker.allowsMultipleSelection=YES;
        picker.allowedFileTypes=@[@"wav",@"aiff",@"aif",@"mp3",@"flac",@"m4a",@"aac",@"caf",@"alac"];
        [picker beginSheetModalForWindow:panel completionHandler:^(NSModalResponse response){
            if (response!=NSModalResponseOK) return;
            for (NSURL *url in picker.URLs)
                if (!dj_mix_enqueue(url.fileSystemRepresentation,NULL,NULL,NULL))
                    self->queue.message=@"A file was unavailable or the queue reached 500 songs.";
            [self refresh];
        }];
    }
    [self refresh];
}
- (void)show {
    if (!panel) [self build];
    if (!queue.running) pair.selectedSegment=dj_deck_base()/2;
    [panel orderFront:nil];
    [self refresh];
    if (!timer) {
        timer=[NSTimer timerWithTimeInterval:.1 repeats:YES block:^(NSTimer *t){ [self refresh]; }];
        [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
    }
}
@end

void dj_open_mix(void) {
    static DJMixPanel *panel;
    if (!panel) panel=[DJMixPanel new];
    [panel show];
}
