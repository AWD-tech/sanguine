// Send keys through Blood's actual NSEvent polling path in a silent test session.
#import <AppKit/AppKit.h>
extern int dj_deck_has_track(int), dj_deck_is_playing(int), dj_key_layout(void);
extern void dj_deck_load_file(int,const char *,const char *,const char *,const char *);
extern void dj_set_master_vol(float);
extern float dj_deck_eq(int,int);
static void tap(NSWindow *w,int code,NSString *c,NSEventModifierFlags mods) {
    for (int i=0;i<2;i++) {
        NSEvent *e=[NSEvent keyEventWithType:i?NSEventTypeKeyUp:NSEventTypeKeyDown location:NSZeroPoint
            modifierFlags:mods timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:w.windowNumber
            context:nil characters:c charactersIgnoringModifiers:c isARepeat:NO keyCode:code];
        [NSApp postEvent:e atStart:NO];
    }
}
__attribute__((constructor)) static void keyboard(void) {
    unsetenv("DYLD_INSERT_LIBRARIES");
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSTimer scheduledTimerWithTimeInterval:0.22 repeats:YES block:^(NSTimer *timer) {
            static int step,n;
            if(++n>80) { NSLog(@"Keyboard timeout at step %d",step);exit(2); }
            NSWindow *w=NSApp.mainWindow;
            if (!w || !w.isKeyWindow) {
                for (NSWindow *console in NSApp.windows) if (console.visible && [console.title isEqual:@"Sanguine"]) {
                    [NSApp activateIgnoringOtherApps:YES];
                    [console makeKeyAndOrderFront:nil];
                }
                return;
            }
            if (step==1 && (!dj_deck_has_track(0)||!dj_deck_has_track(1))) return;
            NSLog(@"Keyboard step %d, layout %d, key %@, bass %.2f",step,dj_key_layout(),NSApp.keyWindow.title,dj_deck_eq(0,0));
            int state=dj_deck_is_playing(0)+2*dj_deck_is_playing(1);
            int expected[]={0,0,1,3,0,3,0,0,1,3,3,3,0,0,0,0,0};
            if(state!=expected[step]) { NSLog(@"FAIL step %d, deck state %d",step,state); exit(3); }
            switch(step++){
                case 0: {
                    dj_set_master_vol(0);
                    NSString *file=[@(getenv("HOME")) stringByAppendingPathComponent:@"Music/a.wav"];
                    for(int d=0;d<2;d++) dj_deck_load_file(d,file.fileSystemRepresentation,"Test","Test","House");
                    break;
                }
                case 1: tap(w,13,@"w",0);break;
                case 2: tap(w,1,@"s",0);break;
                case 3: case 4: case 5: case 7: tap(w,49,@" ",0);break;
                case 6: tap(w,24,@"=",NSEventModifierFlagOption);break;
                case 8: if(dj_key_layout()!=1) exit(4); tap(w,36,@"\r",0);break;
                case 9: tap(w,0,@"a",0);break;
                case 10: if(dj_deck_eq(0,0)<1.04)exit(5);tap(w,0,@"a",NSEventModifierFlagOption);break;
                case 11: if(dj_deck_eq(0,0)!=1)exit(6);tap(w,49,@" ",NSEventModifierFlagShift);break;
                case 12: tap(w,24,@"=",NSEventModifierFlagOption);break;
                case 13: tap(w,3,@"f",NSEventModifierFlagCommand);break;
                case 14: tap(w,13,@"w",0);break;
                case 15: tap(w,53,@"\033",0);break;
                case 16: NSLog(@"PASS standard, laptop mixer, synced start, EQ reset and search focus");exit(0);
            }
        }];
    });
}
