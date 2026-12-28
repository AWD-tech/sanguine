#import "../csrc/mac_app.m"
#import <assert.h>

// Build the panel off-screen with the actual render engine linked.
void live_ui(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
        SGLivePanel *ui=[SGLivePanel new];
        [ui build];
        NSPanel *p=[ui valueForKey:@"panel"];
        NSButton *send=[ui valueForKey:@"sendOSC"];
        NSButton *play=[ui valueForKey:@"play"];
        assert(!send.state && [[ui valueForKey:@"sock"] intValue]<0);
        [ui transport:play];
        assert([play.title isEqualToString:@"Stop loops"]);
        [ui transport:play];
        assert([play.title isEqualToString:@"Play loops"]);
        int grids=0,volumes=0;
        for (NSView *child in p.contentView.subviews) {
            assert(NSContainsRect(p.contentView.bounds,child.frame));
            if ([child isKindOfClass:NSSlider.class]) volumes++;
            if (![child isKindOfClass:NSSegmentedControl.class]) continue;
            NSSegmentedControl *grid=(NSSegmentedControl *)child;
            assert(grid.segmentCount==LiveSteps);
            for (int j=0;j<LiveSteps;j++)
                assert([grid isSelectedForSegment:j]==((dj_live_default((int)grid.tag)>>j)&1));
            [grid setSelected:YES forSegment:0];
            [ui layer:grid];
            grids++;
        }
        assert(grids==LiveLayers && volumes==LiveLayers);
    }
}
