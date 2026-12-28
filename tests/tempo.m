#import "../csrc/library.m"
#import <assert.h>
#import <dlfcn.h>

void wait_for_analysis(void) {
    dispatch_sync(analysisQueue(false),^{});
    dispatch_sync(analysisQueue(true),^{});
}
static void key(SanguineTempoPanel *p,int code,NSEventModifierFlags flags) {
    [p sendEvent:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:flags timestamp:NSProcessInfo.processInfo.systemUptime
        windowNumber:p.windowNumber context:nil characters:@" " charactersIgnoringModifiers:@" "
        isARepeat:NO keyCode:code]];
}

void exercise_tempo_editor(const char *path) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        TempoInfo t={0},raw={0};
        assert(measurePath(@(path),false,&raw,&t) && !t.locked);
        SanguineTempoPanel *p=[SanguineTempoPanel new];
        [p showTrack:@(path)];
        [p populate:t original:raw];
        p.bpm.stringValue=@"120";
        key(p,125,NSEventModifierFlagOption);
        assert(p.bpm.doubleValue==60);
        key(p,126,NSEventModifierFlagOption);
        assert(p.bpm.doubleValue==120);
        key(p,49,0);
        p.firstTap=p.lastTap=NSProcessInfo.processInfo.systemUptime-.5;
        key(p,49,0);
        assert(p.taps==2 && fabs(p.bpm.doubleValue-120)<1);
        p.bpm.stringValue=@"125bpm";
        key(p,36,0);
        assert(p.visible);
        p.bpm.stringValue=@"132,25"; p.offset.stringValue=@"0.25";
        p.status.stringValue=@"Saving protects your grid during reanalysis.";
        if (getenv("TEMPO_SNAPSHOT")) {
            NSView *v=p.contentView;
            [p display];
            [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.3]];
            CGImageRef (*capture)(CGRect,CGWindowListOption,CGWindowID,CGWindowImageOption)=dlsym(RTLD_DEFAULT,"CGWindowListCreateImage");
            CGImageRef image=capture?capture(CGRectNull,kCGWindowListOptionIncludingWindow,p.windowNumber,kCGWindowImageBoundsIgnoreFraming):NULL;
            NSBitmapImageRep *rep=nil;
            if (image) {
                rep=[[NSBitmapImageRep alloc] initWithCGImage:image];
                CGImageRelease(image);
            } else {
                rep=[v bitmapImageRepForCachingDisplayInRect:v.bounds];
                [v cacheDisplayInRect:v.bounds toBitmapImageRep:rep];
            }
            [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
                writeToFile:@(getenv("TEMPO_SNAPSHOT")) atomically:YES];
        }
        key(p,36,0);
        assert(!p.visible);
    }
}

void reset_tempo_editor(const char *path) {
    @autoreleasepool {
        TempoInfo t={0},raw={0};
        assert(measurePath(@(path),false,&raw,&t) && t.locked);
        assert(saveCorrection(raw));
        assert(measurePath(@(path),false,&raw,&t) && !t.locked);
    }
}
