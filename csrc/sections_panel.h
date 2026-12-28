// Native, nonactivating companion to the selected deck pair.
#import "sections_api.h"
extern int dj_deck_base(void);

static NSString *sectionName(int kind) {
    return @[@"Intro",@"Groove",@"Build",@"Drop",@"Break",@"Hook",@"Outro"][kind];
}
static NSColor *sectionColor(int kind) {
    const unsigned colors[]={0x76c6ff,0x71e2bc,0xffbf68,0xff797f,0xb299ff,0xff94d9,0xaebfd3};
    unsigned c=colors[kind];
    return [NSColor colorWithSRGBRed:(c>>16)/255. green:((c>>8)&255)/255. blue:(c&255)/255. alpha:1];
}
static NSString *sectionLabel(const SGSectionMap *map,int i) {
    return [NSString stringWithFormat:@"%d %@",i+1,sectionName(map->kind[i])];
}

@interface SGSectionWave : NSView {
@public SGSectionSnapshot state;
}
@property(copy) void (^selectSection)(int,BOOL);
@end
@implementation SGSectionWave
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event { return YES; }
- (void)mouseDown:(NSEvent *)event {
    CGFloat x=[self convertPoint:event.locationInWindow fromView:nil].x;
    double frame=x*state.frames/self.bounds.size.width;
    for (int i=state.map.count-1;i>=0;i--) {
        if (frame>=state.map.frame[i]) {
            self.selectSection(i,(event.modifierFlags&NSEventModifierFlagShift)!=0);
            return;
        }
    }
}
- (void)drawRect:(NSRect)dirty {
    CGFloat width=self.bounds.size.width, height=self.bounds.size.height;
    [[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:7 yRadius:7] addClip];
    [[NSColor colorWithWhite:.065 alpha:1] setFill];
    NSRectFill(self.bounds);
    SGSectionMap *map=&state.map;
    if (!map->count || state.buffering) {
        NSString *msg=state.buffering?@"Mapping sections when buffering finishes":
                   state.frames?@"No sections detected":@"Load a track to see its sections";
        NSDictionary *attrs=@{NSForegroundColorAttributeName:NSColor.lightGrayColor,
                              NSFontAttributeName:[NSFont systemFontOfSize:13]};
        NSSize size=[msg sizeWithAttributes:attrs];
        [msg drawAtPoint:NSMakePoint((width-size.width)/2,(height-size.height)/2) withAttributes:attrs];
        return;
    }
    CGFloat dx=width/state.frames;
    NSDictionary *attrs=@{NSForegroundColorAttributeName:[NSColor colorWithWhite:.055 alpha:1],
                          NSFontAttributeName:[NSFont systemFontOfSize:11 weight:NSFontWeightBold]};
    for (int i=0;i<map->count;i++) {
        CGFloat left=round(map->frame[i]*dx), right=i+1<map->count?round(map->frame[i+1]*dx):width;
        CGFloat w=right-left-1;
        if (w<=0) continue;
        NSColor *tint=sectionColor(map->kind[i]);
        [[tint colorWithAlphaComponent:i==state.current?.24:.08] setFill];
        NSRectFillUsingOperation(NSMakeRect(left,0,w,height),NSCompositingOperationSourceOver);
        [tint setFill];
        NSRectFill(NSMakeRect(left,0,w,20));
        NSString *label=sectionLabel(map,i);
        if ([label sizeWithAttributes:attrs].width>w-8) label=@(i+1).stringValue;
        if ([label sizeWithAttributes:attrs].width<=w-4)
            [label drawAtPoint:NSMakePoint(left+4,3) withAttributes:attrs];
        for (int j=0;j<state.chain.count;j++) if (state.chain.index[j]==i) {
            [NSColor.whiteColor setFill];
            NSRectFill(NSMakeRect(left,height-3,w,3));
            break;
        }
    }
    int active=-1;
    for (int i=0;i<SGEnvelope;i++) {
        double f=(i+.5)*state.frames/SGEnvelope;
        while (active+1<map->count && f>=map->frame[active+1]) {
            active++;
            [sectionColor(map->kind[active]) setFill];
        }
        if (active<0) continue;
        CGFloat h=map->peak[i]/255.*(height-32);
        NSRectFill(NSMakeRect(i*width/SGEnvelope,(height+20-h)*.5,1.1,h));
    }
    CGFloat x=floor(state.position*dx);
    [NSColor.blackColor setFill]; NSRectFill(NSMakeRect(x-2,0,4,height));
    [NSColor.whiteColor setFill]; NSRectFill(NSMakeRect(x-1,0,2,height));
}
@end

@interface SGSectionsPanel : NSObject <NSWindowDelegate> {
    NSPanel *panel;
    NSTimer *timer;
    NSSegmentedControl *mode;
    SGSectionWave *wave[2];
    NSTextField *track[2], *position[2], *queue[2], *hint;
    NSButton *pads[2][8], *clear[2], *sync[2], *fill[2];
    int base;
}
- (void)show;
@end

@implementation SGSectionsPanel
- (NSTextField *)text:(NSRect)frame size:(int)size {
    NSTextField *l=[NSTextField labelWithString:@""];
    l.frame=frame;
    l.font=[NSFont systemFontOfSize:size weight:size>13?NSFontWeightSemibold:NSFontWeightRegular];
    l.lineBreakMode=NSLineBreakByTruncatingTail;
    [panel.contentView addSubview:l];
    return l;
}
- (NSButton *)button:(NSString *)text frame:(NSRect)frame tag:(int)tag {
    NSButton *b=[NSButton buttonWithTitle:text target:self action:@selector(action:)];
    b.frame=frame;
    b.tag=tag;
    [panel.contentView addSubview:b];
    return b;
}
- (void)refresh {
    base=dj_deck_base();
    for (int row=0;row<2;row++) {
        SGSectionSnapshot *s=&wave[row]->state;
        dj_section_snapshot(base+row,s);
        [wave[row] setNeedsDisplay:YES];
        NSString *title=s->frames?[NSString stringWithUTF8String:s->title]:@"Empty deck";
        track[row].stringValue=[NSString stringWithFormat:@"%d    %@",base+row+1,title?:@"Untitled"];
        BOOL ready=s->map.count && !s->buffering;
        NSString *now=ready && s->current>=0 ? sectionLabel(&s->map,s->current):@"";
        position[row].stringValue=ready?[NSString stringWithFormat:@"%@    %.1f BPM",now,s->bpm]:@"";
        fill[row].enabled=ready && s->cues<8;
        sync[row].enabled=ready && !s->controlled && s->bpm>40;
        clear[row].enabled=s->chain.count>0;
        NSMutableArray *list=[NSMutableArray array];
        for (int j=0;j<s->chain.count;j++) [list addObject:sectionLabel(&s->map,s->chain.index[j])];
        queue[row].stringValue=s->controlled?@"Timecode is controlling this deck.":
            list.count? [NSString stringWithFormat:@"Up next    %@",[list componentsJoinedByString:@"   →   "]]:
            @"Queue empty";
        queue[row].toolTip=queue[row].stringValue;
        for (int pad=0;pad<8;pad++) {
            NSButton *b=pads[row][pad];
            int i=section_pad_index(s->map.count,pad);
            b.enabled=ready && !s->controlled && i>=0;
            b.title=i>=0 && ready?sectionLabel(&s->map,i):@"—";
            b.font=[NSFont systemFontOfSize:12 weight:i==s->current?NSFontWeightBold:NSFontWeightRegular];
            b.contentTintColor=i>=0?sectionColor(s->map.kind[i]):nil;
        }
    }
}
- (void)send:(int)command row:(int)row index:(int)i {
    SGSectionSnapshot *s=&wave[row]->state;
    int result=dj_section_action(base+row,s->generation,command,i);
    if (result==SGUnavailable) hint.stringValue=@"Load both tracks and wait for analysis before syncing.";
    else if (result==SGQueueFull) hint.stringValue=@"The queue holds eight sections. Clear it or let the next section play.";
    else if (result==SGTransportBusy) hint.stringValue=@"Release timecode, loops, jog or reverse. Use an independent reference deck.";
    else if (result==SGPlayMismatch) hint.stringValue=@"Play both decks or pause both before aligning.";
    else if (result==SGNoMatch) hint.stringValue=@"No matching phrase ahead. Move closer to the other deck’s next section.";
    else if (command==SGFill) hint.stringValue=[NSString stringWithFormat:@"Added %d new hot cues. Existing cues kept.",result];
    else if (command==SGAlign) hint.stringValue=@"Tempo matched. The next two section starts are aligned.";
    else if (command==SGClear) hint.stringValue=@"Queue cleared. Playback continues normally.";
    else if (command==SGAppend) hint.stringValue=@"Queued for the end of the current section. Release any loops to advance.";
    else hint.stringValue=@"Moved to the section start and cleared this deck’s queue.";
    [self refresh];
}
- (void)pick:(int)i row:(int)row shift:(BOOL)shift {
    [self send:(shift || mode.selectedSegment==1)?SGAppend:SGJump row:row index:i];
}
- (void)action:(NSButton *)b {
    int row=(int)b.tag/100, code=(int)b.tag%100;
    if (code>=10) [self send:code-10 row:row index:0];
    else [self pick:section_pad_index(wave[row]->state.map.count,code) row:row
               shift:(NSEvent.modifierFlags&NSEventModifierFlagShift)!=0];
}
- (void)build {
    NSRect rect=NSMakeRect(0,0,856,504);
    panel=[[NSPanel alloc] initWithContentRect:rect
         styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskNonactivatingPanel
         backing:NSBackingStoreBuffered defer:NO];
    panel.delegate=self;
    panel.title=@"Sanguine · Sections";
    panel.floatingPanel=YES;
    panel.becomesKeyOnlyIfNeeded=YES;
    panel.collectionBehavior=NSWindowCollectionBehaviorFullScreenAuxiliary;
    panel.appearance=[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    panel.releasedWhenClosed=NO;
    panel.contentView=[[DJFXView alloc] initWithFrame:rect];
    mode=[NSSegmentedControl segmentedControlWithLabels:@[@"Jump",@"Chain"] trackingMode:NSSegmentSwitchTrackingSelectOne target:nil action:nil];
    mode.frame=NSMakeRect(20,14,165,26);
    mode.selectedSegment=0;
    [panel.contentView addSubview:mode];
    [self text:NSMakeRect(201,19,636,21) size:13].stringValue=@"Click a section to jump. Chain or Shift-click to queue it for the next boundary.";
    __weak SGSectionsPanel *weakSelf=self;
    for (int row=0;row<2;row++) {
        int y=56+row*210, tag=row*100;
        track[row]=[self text:NSMakeRect(21,y+3,334,24) size:15];
        position[row]=[self text:NSMakeRect(357,y+5,217,22) size:13];
        position[row].alignment=NSTextAlignmentRight;
        fill[row]=[self button:@"Fill empty cues" frame:NSMakeRect(582,y-2,128,30) tag:tag+10+SGFill];
        fill[row].toolTip=@"Copy automatic cue points to empty hot cue slots. Existing cues stay unchanged.";
        sync[row]=[self button:@"Phrase Sync" frame:NSMakeRect(710,y-2,129,30) tag:tag+10+SGAlign];
        sync[row].toolTip=@"Match tempo and move this deck so both next sections start together. Play both decks or pause both.";
        wave[row]=[[SGSectionWave alloc] initWithFrame:NSMakeRect(21,y+35,814,78)];
        wave[row].selectSection=^(int index,BOOL shift){ [weakSelf pick:index row:row shift:shift]; };
        [panel.contentView addSubview:wave[row]];
        for (int i=0;i<8;i++)
            pads[row][i]=[self button:@"—" frame:NSMakeRect(18+i*102.5,y+119,102,31) tag:tag+i];
        queue[row]=[self text:NSMakeRect(21,y+159,696,22) size:12];
        clear[row]=[self button:@"Clear queue" frame:NSMakeRect(718,y+151,121,30) tag:tag+10+SGClear];
        NSBox *line=[[NSBox alloc] initWithFrame:NSMakeRect(21,y+193,814,1)];
        line.boxType=NSBoxSeparator;
        [panel.contentView addSubview:line];
    }
    hint=[self text:NSMakeRect(21,474,814,22) size:13];
    hint.stringValue=@"Section labels are estimates. The eight automatic pads stay separate from your saved hot cues.";
    [panel center];
}
- (void)show {
    if (!panel) [self build];
    [self refresh];
    [panel orderFront:nil];
    if (!timer) timer=[NSTimer scheduledTimerWithTimeInterval:.12 repeats:YES block:^(NSTimer *t){ [self refresh]; }];
}
- (void)windowWillClose:(NSNotification *)note { [timer invalidate]; timer=nil; }
@end

void dj_open_sections(void) {
    static SGSectionsPanel *sections;
    if (!sections) sections=[SGSectionsPanel new];
    [sections show];
}
