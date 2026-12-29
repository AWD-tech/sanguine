// Included by library.m. Use the same collection snapshots and audio routing as
// the decks. Selecting a row only draws a waveform. Audition requires a click.
#import "audition.h"
extern NSArray *dj_browser_lists(void);
extern NSDictionary *dj_browser_row(NSDictionary *);
extern int dj_mix_enqueue(const char *,const char *,const char *,const char *) __attribute__((weak_import));

static int browseScore(NSDictionary *ref, NSDictionary *row) {
    NSString *a=ref[@"key"], *b=row[@"key"];
    int first=a.intValue, second=b.intValue, score=0;
    if (first>=1 && first<=12 && second>=1 && second<=12) {
        int diff=abs(first-second);
        BOOL same=[a hasSuffix:@"A"]==[b hasSuffix:@"A"];
        if (!diff) score+=same?45:41;
        else if (same && (diff==1 || diff==11)) score+=37;
    }
    double x=[ref[@"bpm"] doubleValue],y=[row[@"bpm"] doubleValue];
    if (x>0 && y>0) {
        double ratio=fmax(x,y)/fmin(x,y);
        double error=fmin(ratio-1,fabs(ratio*.5-1));
        score+=(int)round(fmax(0,40-error*400));
    }
    NSString *genre=ref[@"genre"];
    if (genre.length && [row[@"genre"] length] && [genre caseInsensitiveCompare:row[@"genre"]]==NSOrderedSame)
        score+=15;
    return score;
}

@interface SGAuditionWave : NSView
@property(nonatomic,copy) NSData *peaks;
@property(nonatomic) float position;
@property(nonatomic,copy) void (^seek)(float);
@end
@implementation SGAuditionWave
- (void)drawRect:(NSRect)dirty {
    NSRect b=self.bounds;
    [NSColor.textBackgroundColor setFill]; NSRectFill(b);
    if (!_peaks) return;
    const float *bins=_peaks.bytes;
    [NSColor.systemBlueColor setFill];
    CGFloat w=b.size.width/AUDITION_BINS;
    for (int i=0;i<AUDITION_BINS;i++) {
        CGFloat h=MAX(1,sqrt(bins[i])*(b.size.height-4));
        NSRectFill(NSMakeRect(w*i,(b.size.height-h)*.5,MAX(1,w-.45),h));
    }
    if (_position>=0) {
        [NSColor.systemRedColor setFill];
        NSRectFill(NSMakeRect(_position*b.size.width,0,2,b.size.height));
    }
}
- (void)mouseDown:(NSEvent *)event {
    if (_peaks && _seek) _seek([self convertPoint:event.locationInWindow fromView:nil].x/self.bounds.size.width);
}
@end

@interface SGBrowse : NSObject <NSTableViewDataSource,NSTableViewDelegate,NSWindowDelegate,NSSearchFieldDelegate,NSSplitViewDelegate> {
    NSPanel *panel;
    NSTableView *table[2];
    NSSearchField *filter[2];
    NSPopUpButton *source[2];
    NSButton *match, *listen;
    NSTextField *info, *reference;
    SGAuditionWave *wave;
    NSArray *all, *collections, *rows[2];
    NSDictionary *anchor, *selected;
    NSTimer *timer;
    uint64_t token;
    NSInteger request;
    dispatch_queue_t decoding;
}
- (void)open:(NSDictionary *)track;
@end

@implementation SGBrowse
- (CGFloat)splitView:(NSSplitView *)s constrainMinCoordinate:(CGFloat)x ofSubviewAt:(NSInteger)i { return 360; }
- (CGFloat)splitView:(NSSplitView *)s constrainMaxCoordinate:(CGFloat)x ofSubviewAt:(NSInteger)i { return s.bounds.size.width-360; }
- (void)build {
    decoding=dispatch_queue_create("dev.sanguine.wave-preview",DISPATCH_QUEUE_SERIAL);
    panel=[[NSPanel alloc] initWithContentRect:NSMakeRect(0,0,1020,560)
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskResizable backing:NSBackingStoreBuffered defer:NO];
    panel.minSize=NSMakeSize(860,410);
    panel.delegate=self;
    panel.title=@"Sanguine · Dual Browse";
    panel.releasedWhenClosed=NO;
    [panel center];
    NSView *content=panel.contentView;
    NSSplitView *split=[[NSSplitView alloc] initWithFrame:NSMakeRect(12,145,996,363)];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(keyFormatChanged:) name:SGKeyFormatChanged object:nil];
    split.vertical=YES;
    split.dividerStyle=NSSplitViewDividerStyleThin;
    split.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
    split.delegate=self;
    [content addSubview:split];
    for (int i=0;i<2;i++) {
        NSView *side=[[NSView alloc] initWithFrame:NSMakeRect(0,0,497,363)];
        [split addSubview:side];
        source[i]=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(2,328,154,28) pullsDown:NO];
        source[i].target=self;source[i].action=@selector(change:);
        source[i].autoresizingMask=NSViewMinYMargin;
        [side addSubview:source[i]];
        filter[i]=[[NSSearchField alloc] initWithFrame:NSMakeRect(163,329,330,26)];
        filter[i].placeholderString=i?@"Search right library":@"Search left library";
        filter[i].autoresizingMask=NSViewWidthSizable|NSViewMinYMargin;
        filter[i].delegate=self;
        [side addSubview:filter[i]];
        NSScrollView *scroll=[[NSScrollView alloc] initWithFrame:NSMakeRect(3,0,491,320)];
        scroll.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
        scroll.hasVerticalScroller=YES;scroll.hasHorizontalScroller=NO;
        table[i]=[[NSTableView alloc] initWithFrame:scroll.bounds];
        table[i].rowHeight=23;
        table[i].usesAlternatingRowBackgroundColors=YES;
        table[i].columnAutoresizingStyle=NSTableViewNoColumnAutoresizing;
        for (NSString *key in (i?@[@"title",@"artist",@"bpm",@"key",@"score"]:@[@"title",@"artist",@"bpm",@"key"])) {
            NSTableColumn *col=[[NSTableColumn alloc] initWithIdentifier:key];
            col.title=[key isEqual:@"bpm"]?@"BPM":[key isEqual:@"score"]?@"Fit":key.capitalizedString;
            BOOL wide=[key isEqual:@"title"] || [key isEqual:@"artist"];
            col.minWidth=wide?80:([key isEqual:@"key"]?59:45);
            col.width=wide?([key isEqual:@"title"]?188:119):54;
            col.resizingMask=wide?NSTableColumnAutoresizingMask|NSTableColumnUserResizingMask:NSTableColumnUserResizingMask;
            col.editable=NO;
            [table[i] addTableColumn:col];
        }
        table[i].columnAutoresizingStyle=NSTableViewUniformColumnAutoresizingStyle;
        table[i].delegate=self;table[i].dataSource=self;
        table[i].target=self; table[i].action=@selector(clicked:);
        scroll.documentView=table[i];
        [table[i] sizeToFit];
        [side addSubview:scroll];
    }
    [split adjustSubviews];
    match=[NSButton checkboxWithTitle:@"Match right to left" target:self action:@selector(change:)];
    match.frame=NSMakeRect(15,520,162,26);match.autoresizingMask=NSViewMinYMargin;
    [content addSubview:match];
    reference=[NSTextField labelWithString:@""];
    reference.frame=NSMakeRect(182,523,720,20);
    reference.autoresizingMask=NSViewMinYMargin|NSViewWidthSizable;
    reference.lineBreakMode=NSLineBreakByTruncatingTail;
    [content addSubview:reference];
    NSButton *refresh=[NSButton buttonWithTitle:@"Refresh" target:self action:@selector(refresh:)];
    refresh.frame=NSMakeRect(912,518,95,30);refresh.autoresizingMask=NSViewMinYMargin|NSViewMinXMargin;
    [content addSubview:refresh];
    info=[NSTextField labelWithString:@"Select a track for its waveform."];
    info.frame=NSMakeRect(16,114,988,20);
    info.autoresizingMask=NSViewWidthSizable;
    info.lineBreakMode=NSLineBreakByTruncatingTail;
    [content addSubview:info];
    wave=[[SGAuditionWave alloc] initWithFrame:NSMakeRect(16,49,988,60)];
    wave.autoresizingMask=NSViewWidthSizable;
    __weak SGBrowse *weak=self;
    wave.seek=^(float pos){ [weak play:pos]; };
    [content addSubview:wave];
    NSArray *labels=@[@"Preview in Cue",@"Add to Automix",@"Deck 1",@"Deck 2",@"Deck 3",@"Deck 4"];
    for (int i=0;i<labels.count;i++) {
        NSButton *b=[NSButton buttonWithTitle:labels[i] target:self action:@selector(act:)];
        b.frame=NSMakeRect(i<2?12+150*i:330+(i-2)*94,9,i<2?150:94,31);
        b.tag=i;
        if (!i) listen=b;
        [content addSubview:b];
    }
}
- (void)play:(float)pos {
    if (!wave.peaks) { info.stringValue=@"Select a readable local file and wait for its waveform."; return; }
    if (!dj_audition_play(pos)) info.stringValue=@"Choose split or multichannel monitoring in Studio → Cue to preview privately.";
    else info.stringValue=[@"Cue only · " stringByAppendingString:selected[@"title"]?:@""];
}
- (void)act:(NSButton *)sender {
    NSString *path=selected[@"path"];
    if (!path.length || ![NSFileManager.defaultManager isReadableFileAtPath:path]) {
        info.stringValue=@"Select an available local track. Online entries can be used for matching."; return;
    }
    if (sender.tag==0) {
        if (dj_audition_position()>=0) dj_audition_play(-1);
        else [self play:0];
        return;
    }
    const char *title=[selected[@"title"] UTF8String],*artist=[selected[@"artist"] UTF8String],*genre=[selected[@"genre"] UTF8String];
    if (sender.tag==1) {
        int n=dj_mix_enqueue?dj_mix_enqueue(path.fileSystemRepresentation,title,artist,genre):0;
        info.stringValue=n?[NSString stringWithFormat:@"Queued for Automix · %d in queue",n]:@"Could not add this file. Check the queue and file.";
        return;
    }
    int deck=(int)sender.tag-2;
    if (dj_deck_is_playing(deck) || dj_deck_is_loading(deck)) { info.stringValue=@"That deck is busy. Choose an idle deck.";return; }
    dj_audition_play(-1);
    dj_deck_load_file(deck,path.fileSystemRepresentation,title,artist,genre);
    info.stringValue=[NSString stringWithFormat:@"Loading deck %d · %@",deck+1,selected[@"title"]];
}
- (void)selectTrack:(NSDictionary *)track {
    selected=track;
    uint64_t ticket=token=dj_audition_clear();
    wave.peaks=nil;wave.needsDisplay=YES;
    NSString *path=track[@"path"];
    if (!track) { info.stringValue=@"Choose a track. Click its waveform to preview in Cue.";return; }
    if (!path.length) { info.stringValue=@"Online reference · Matching uses available metadata. Preview requires local audio.";return; }
    info.stringValue=[NSString stringWithFormat:@"Drawing waveform · %@",track[@"title"]];
    dispatch_async(decoding,^{ @autoreleasepool {
        float bins[AUDITION_BINS];
        BOOL ok=dj_audition_load(ticket,path.fileSystemRepresentation,bins);
        NSData *peaks=ok?[NSData dataWithBytes:bins length:sizeof bins]:nil;
        dispatch_async(dispatch_get_main_queue(),^{
            if (ticket!=self->token) return;
            self->wave.peaks=peaks; self->wave.needsDisplay=YES;
            self->info.stringValue=[NSString stringWithFormat:@"%@ · %@",track[@"title"],ok?@"Click waveform to preview in Cue":@"Audio unavailable"];
        });
    }});
}
- (void)reload:(int)i {
    NSInteger pick=source[i].indexOfSelectedItem;
    NSArray *pool=pick>=3 && pick-3<collections.count?collections[pick-3][@"rows"]:all;
    BOOL ranking=i && anchor && match.state==NSControlStateValueOn;
    NSMutableArray *next=[NSMutableArray array];
    for (NSDictionary *item in pool) {
        NSDictionary *row=dj_browser_row(item);
        if ((pick==1 || pick==2) && ![row[@"source"] isEqual:source[i].titleOfSelectedItem]) continue;
        if (!matchesTrack(row,nil,filter[i].stringValue)) continue;
        if (ranking && (([anchor[@"path"] length] && [anchor[@"path"] isEqual:row[@"path"]]) ||
            (![anchor[@"path"] length] && [anchor[@"title"] isEqual:row[@"title"]] && [anchor[@"artist"] isEqual:row[@"artist"]]))) continue;
        if (ranking) {
            NSMutableDictionary *candidate=[row mutableCopy];
            candidate[@"score"]=@(browseScore(anchor,row));
            [next addObject:candidate];
        } else [next addObject:row];
    }
    if (ranking) [next sortUsingDescriptors:@[[NSSortDescriptor sortDescriptorWithKey:@"score" ascending:NO]]];
    [table[i] deselectAll:nil];
    rows[i]=next;
    [table[i] reloadData];
    [self updateReference];
}
- (void)keyFormatChanged:(NSNotification *)note {
    if (!panel.visible) return;
    for (int i=0;i<2;i++) [table[i] reloadDataForRowIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0,rows[i].count)]
        columnIndexes:[NSIndexSet indexSetWithIndex:[table[i] columnWithIdentifier:@"key"]]];
    [self updateReference];
}
- (void)updateReference {
    reference.stringValue=!anchor?@"Select a left track to rank the right side by BPM, key and genre.":
        [NSString stringWithFormat:@"%@ · %@  %@   %@ BPM   %@",match.state?@"Matching":@"Reference",anchor[@"title"],
          sgDisplayKey(anchor[@"key"]),[anchor[@"bpm"] doubleValue]>0?anchor[@"bpm"]:@"—",anchor[@"genre"]?:@""];
}
- (void)change:(id)sender {
    if (sender==source[0] || sender==filter[0]) { anchor=nil; [self reload:0]; }
    if (selected!=anchor) [self selectTrack:anchor];
    [self reload:1];
}
- (void)controlTextDidChange:(NSNotification *)note { [self change:note.object]; }
- (NSInteger)numberOfRowsInTableView:(NSTableView *)view { return rows[view==table[1]].count; }
- (id)tableView:(NSTableView *)view objectValueForTableColumn:(NSTableColumn *)col row:(NSInteger)n {
    id val=rows[view==table[1]][n][col.identifier];
    if ([col.identifier isEqual:@"key"]) return sgDisplayKey(val);
    if ([col.identifier isEqual:@"bpm"]) return [val doubleValue]>0?[NSString stringWithFormat:@"%.1f",[val doubleValue]]:@"—";
    return val?:@"";
}
- (void)clicked:(NSTableView *)view {
    NSInteger n=view.clickedRow;
    int i=view==table[1];
    if (n>=0 && n<rows[i].count && selected!=rows[i][n]) [self selectTrack:rows[i][n]];
}
- (void)tableViewSelectionDidChange:(NSNotification *)note {
    NSTableView *view=note.object;
    int i=view==table[1];
    NSInteger n=view.selectedRow;
    if (n<0 || n>=rows[i].count) return;
    NSDictionary *track=rows[i][n];
    if (!i) { anchor=track; [self reload:1]; }
    [self selectTrack:track];
}
- (void)refresh:(id)sender { [self open:anchor]; }
- (void)open:(NSDictionary *)track {
    if (!panel) [self build];
    if (track && track!=anchor) {
        match.state=NSControlStateValueOn;
        filter[1].stringValue=@"";
        [source[1] selectItemAtIndex:0];
    }
    anchor=track?dj_browser_row(track):nil;
    [self selectTrack:anchor];
    [panel makeKeyAndOrderFront:nil];
    NSInteger generation=++request;
    collections=dj_browser_lists();
    for (int i=0;i<2;i++) {
        NSString *previous=source[i].titleOfSelectedItem;
        [source[i] removeAllItems];
        [source[i] addItemsWithTitles:@[@"All Audio",@"Local",@"SoFTTSeek"]];
        for (NSDictionary *list in collections)
            [source[i] addItemWithTitle:[@"Playlist · " stringByAppendingString:list[@"name"]]];
        if (previous) [source[i] selectItemWithTitle:previous];
    }
    dispatch_async(libraryQueue(),^{
        NSArray *snapshot=localTracks();
        dispatch_async(dispatch_get_main_queue(),^{
            if (generation!=self->request) return;
            self->all=snapshot;
            [self reload:0]; [self reload:1];
        });
    });
    if (!timer) timer=[NSTimer scheduledTimerWithTimeInterval:.05 repeats:YES block:^(NSTimer *t){
        float pos=dj_audition_position();
        if (self->wave.position==pos) return;
        self->wave.position=pos;self->wave.needsDisplay=YES;
        self->listen.title=pos>=0?@"Stop Preview":@"Preview in Cue";
    }];
}
- (void)windowWillClose:(NSNotification *)note {
    request++;
    [timer invalidate];timer=nil;
    [self selectTrack:nil];
}
@end
static SGBrowse *dualBrowser;
void dj_browse_track(NSDictionary *track) {
    if (!dualBrowser) dualBrowser=[SGBrowse new];
    [dualBrowser open:track];
}
void dj_open_browser(void) { dj_browse_track(nil); }
