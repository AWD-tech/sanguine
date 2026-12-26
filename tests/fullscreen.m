// Test-only AppKit driver loaded into a fresh copy of Sanguine. Capture the
// app's windows together: the Metal drawable alone misses native overlays.
#import <AppKit/AppKit.h>
#import <dlfcn.h>

static NSBitmapImageRep *header(NSWindow *win) {
    CGImageRef (*capture)(CGRect, CFArrayRef, CGWindowImageOption) =
        dlsym(RTLD_DEFAULT, "CGWindowListCreateImageFromArray");
    if (!capture) { NSLog(@"Window capture unavailable"); exit(2); }
    CFMutableArrayRef ids = CFArrayCreateMutable(NULL, 0, NULL);
    for (NSWindow *other in NSApp.windows) {
        if (other.visible && other != win && NSIntersectsRect(other.frame, win.frame))
            CFArrayAppendValue(ids, (void *)(uintptr_t)other.windowNumber);
    }
    CFArrayAppendValue(ids, (void *)(uintptr_t)win.windowNumber);
    CGRect rect = CGRectMake(NSMinX(win.frame), NSMaxY(NSScreen.screens.firstObject.frame) -
                             NSMaxY(win.frame), 280, 55);
    CGImageRef image = capture(rect, ids, kCGWindowImageBoundsIgnoreFraming | kCGWindowImageNominalResolution);
    CFRelease(ids);
    if (!image) return nil;
    NSBitmapImageRep *bmp = [[NSBitmapImageRep alloc] initWithCGImage:image];
    CGImageRelease(image);
    return bmp;
}

static BOOL selected(NSBitmapImageRep *bmp, int x) {
    int blue = 0;
    for (int i = x - 14; i < x + 14; i += 2) {
        for (int j = 20; j < 34; j += 2) {
            NSColor *c = [[bmp colorAtX:i y:j] colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
            if (c.blueComponent > 0.7 && c.redComponent < 0.35) blue++;
        }
    }
    return blue > 30;
}

static void click(NSWindow *win, int x) {
    NSPoint pt = NSMakePoint(x, NSHeight(win.frame) - 27);
    for (int type = NSEventTypeLeftMouseDown; type <= NSEventTypeLeftMouseUp; ++type) {
        [NSApp postEvent:[NSEvent mouseEventWithType:type location:pt modifierFlags:0
            timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:win.windowNumber
            context:nil eventNumber:0 clickCount:1 pressure:1] atStart:NO];
    }
}

__attribute__((constructor)) static void testFullscreen(void) {
    unsetenv("DYLD_INSERT_LIBRARIES");
    dispatch_async(dispatch_get_main_queue(), ^{
        NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
        __block int step = 0, cycles = 0;
        [center addObserverForName:NSWindowDidEnterFullScreenNotification object:nil queue:nil
                        usingBlock:^(NSNotification *n) { step = 2; }];
        [center addObserverForName:NSWindowDidExitFullScreenNotification object:nil queue:nil
                        usingBlock:^(NSNotification *n) { step = 6; }];
        NSDate *limit = [NSDate dateWithTimeIntervalSinceNow:35];
        [NSTimer scheduledTimerWithTimeInterval:0.15 repeats:YES block:^(NSTimer *timer) {
            NSWindow *w = NSApp.mainWindow;
            if (limit.timeIntervalSinceNow < 0) {
                NSLog(@"FAIL at step %d of cycle %d", step, cycles + 1);
                exit(1);
            }
            if (!w.visible || step == 1 || step == 5) return;
            NSBitmapImageRep *bmp = header(w);
            if (!bmp) return;
            BOOL wide = NSWidth(w.frame) >= 1360;
            int scope = 108, timeline = wide ? 167 : 160, fx = wide ? 232 : 219;
            BOOL full = (w.styleMask & NSWindowStyleMaskFullScreen) != 0;
            if (step == 0 && !full && w.toolbar.visible && selected(bmp, scope)) {
                step = 1;
                [w toggleFullScreen:nil];
            } else if (step == 2 && full && selected(bmp, scope)) {
                step = 3;
                click(w, timeline);
            } else if (step == 3 && selected(bmp, timeline)) {
                step = 4;
                click(w, fx);
            } else if (step == 4 && selected(bmp, fx)) {
                step = 5;
                [w toggleFullScreen:nil];
            } else if (step == 6 && !full && w.toolbar.visible && selected(bmp, fx)) {
                step = 7;
                click(w, scope);
            } else if (step == 7 && selected(bmp, scope)) {
                NSLog(@"PASS fullscreen, Timeline, FX Board, exit, Scope (cycle %d)", ++cycles);
                if (cycles == 2) exit(0);
                step = 0;
            }
        }];
    });
}
