#import "../csrc/mac_app.m"
#import <assert.h>
extern void mix_render(void);
void mix_ui(const char *path) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
        assert(!dj_mix_enqueue("/missing/signal.wav",NULL,NULL,NULL));
        assert(!dj_mix_enqueue("https://invalid.example",NULL,NULL,NULL));
        assert(dj_mix_enqueue(path,"First track","Sample","Test")==1);
        assert(dj_mix_enqueue(path,"Second track",NULL,NULL)==2);
        assert(dj_mix_enqueue(path,"Third track",NULL,NULL)==3);
        DJMixPanel *ui=[DJMixPanel new];
        [ui build];
        NSSegmentedControl *pair=[ui valueForKey:@"pair"];
        pair.selectedSegment=0;
        [ui refresh];
        NSPanel *p=[ui valueForKey:@"panel"];
        NSView *v=p.contentView;
        int sliders=0;
        for(NSView *child in v.subviews) {
            assert(NSContainsRect(v.bounds,child.frame));
            if ([child isKindOfClass:NSSlider.class]) ++sliders;
        }
        assert(sliders==12);
        if (getenv("MIX_SNAPSHOT")) {
            NSBitmapImageRep *rep=[v bitmapImageRepForCachingDisplayInRect:v.bounds];
            [v cacheDisplayInRect:v.bounds toBitmapImageRep:rep];
            [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@(getenv("MIX_SNAPSHOT")) atomically:YES];
        }
        NSButton *start=[ui valueForKey:@"start"];
        assert(start.enabled);
        [ui change:start];
        DJMixQueue *q=[ui valueForKey:@"queue"];
        assert(q.running);
        MixStatus s;
        int transitions=0;
        BOOL fading=NO;
        for(int j=0;j<3000 && q.running;j++) {
            dj_mix_status(&s);
            if (s.deck[0].loading || s.deck[1].loading) [NSThread sleepForTimeInterval:.005];
            else mix_render();
            if (s.fading && !fading) ++transitions;
            fading=s.fading;
            [ui refresh];
        }
        dj_mix_status(&s);
        if (mixQueue.count) NSLog(@"Queue stopped early. %@",q.message);
        assert(!q.running && mixQueue.count==0 && transitions==2);
        assert(s.deck[0].playing && !s.deck[1].playing && !strcmp(s.deck[0].title,"Third track"));
        puts("PASS offscreen AppKit panel, file validation, queue decode and two alternating transitions");
    }
}
