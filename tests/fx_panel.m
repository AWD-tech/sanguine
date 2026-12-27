#import <AppKit/AppKit.h>
#import "../csrc/fx_api.h"
#import <assert.h>
#import <dlfcn.h>

void exercise_panel(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [NSApp finishLaunching];
        dj_show_fx();
        NSPanel *panel=nil;
        for(NSWindow *w in NSApp.windows) if([w.title containsString:@"FX + Key"]) panel=(NSPanel *)w;
        assert(panel);
        NSSegmentedControl *decks=nil,*types=nil,*scope=nil;
        NSButton *check=nil;
        for(NSView *view in panel.contentView.subviews) {
            if([view isKindOfClass:NSSegmentedControl.class]) {
                NSSegmentedControl *control=(id)view;
                if(control.segmentCount==4) decks=control;
                if([[control labelForSegment:0] isEqual:@"Off"]) types=control;
                if([[control labelForSegment:0] isEqual:@"Full mix"]) scope=control;
            } else if([view isKindOfClass:NSButton.class] && [[(NSButton *)view title] containsString:@"automatically"]) check=(id)view;
        }
        assert(decks && types && scope && check);
        decks.selectedSegment=2;
        [decks sendAction:decks.action to:decks.target];
        types.selectedSegment=FX_ECHO;
        [types sendAction:types.action to:types.target];
        scope.selectedSegment=1;
        [scope sendAction:scope.action to:scope.target];
        assert(dj_fx_get(2,FX_TYPE)==FX_ECHO && dj_fx_get(2,FX_SCOPE)==1);
        [check performClick:nil];
        assert(!dj_fx_auto_enabled());
        [check performClick:nil];
        dj_fx_auto_stems(0);
        dj_fx_init();
        assert(dj_fx_auto_enabled());
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.3]];
        NSString *path=@(getenv("SANGUINE_PANEL_TEST"));
        if(path.isAbsolutePath) {
            CGImageRef (*capture)(CGRect,CGWindowListOption,CGWindowID,CGWindowImageOption)=dlsym(RTLD_DEFAULT,"CGWindowListCreateImage");
            CGImageRef image=capture?capture(CGRectNull,kCGWindowListOptionIncludingWindow,panel.windowNumber,kCGWindowImageBoundsIgnoreFraming):NULL;
            assert(image);
            NSBitmapImageRep *rep=[[NSBitmapImageRep alloc] initWithCGImage:image];
            CGImageRelease(image);
            assert([[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:path atomically:YES]);
        }
        [panel close];
        puts("PASS performance panel deck selection, FX controls and preference restore");
    }
}
