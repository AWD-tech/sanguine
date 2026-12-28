#import "../csrc/mac_app.m"
#import <assert.h>
void sections_ui(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
        SGSectionsPanel *ui=[SGSectionsPanel new];
        [ui build]; [ui refresh];
        NSPanel *p=[ui valueForKey:@"panel"];
        NSSegmentedControl *mode=[ui valueForKey:@"mode"];
        mode.selectedSegment=1;
        for (NSView *v in p.contentView.subviews) if ([v isKindOfClass:NSButton.class] && v.tag==2) {
            NSButton *b=(NSButton *)v;
            assert(b.enabled && [b.title isEqualToString:@"3 Break"]);
            [ui action:b];
        }
        SGSectionSnapshot s;
        assert(dj_section_snapshot(0,&s) && s.chain.count==1 && s.chain.index[0]==2);
        NSView *v=p.contentView;
        for (NSView *child in v.subviews) assert(NSContainsRect(v.bounds,child.frame));
        NSBitmapImageRep *rep=[v bitmapImageRepForCachingDisplayInRect:v.bounds];
        [v cacheDisplayInRect:v.bounds toBitmapImageRep:rep];
        if (getenv("SECTIONS_SNAPSHOT")) [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@(getenv("SECTIONS_SNAPSHOT")) atomically:YES];
    }
}
