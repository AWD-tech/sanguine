#import "../csrc/library.m"
#import <assert.h>
#import <dlfcn.h>
static void exercisePanel(void) {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    dj_show_library();
    [NSTimer scheduledTimerWithTimeInterval:.22 repeats:YES block:^(NSTimer *timer) {
        static int step=0;
        SanguineLibrary *ui=libraryWindow;
        NSPanel *panel=[ui valueForKey:@"panel"];
        NSTableView *table=[ui valueForKey:@"table"];
        NSSegmentedControl *tabs=[ui valueForKey:@"tabs"];
        NSPopUpButton *chooser=[ui valueForKey:@"chooser"];
        if (step==1) {
            assert(table.numberOfRows==3);
            [ui create:nil];
        }
        if (step==2) {
            NSDictionary *fields=[ui valueForKey:@"ruleFields"];
            [fields[@"name"] setStringValue:@"Peak hour"];
            [fields[@"genre"] setStringValue:@"House"];
            [fields[@"min"] setStringValue:@"130"];
            [ui previewRules:nil];
        }
        if (step==4) [ui save:nil];
        if (step==6) {
            assert(table.numberOfRows==1 && [chooser.titleOfSelectedItem isEqual:@"Peak hour"]);
            [ui edit:nil];
        }
        if (step==7) {
            NSDictionary *fields=[ui valueForKey:@"ruleFields"];
            [fields[@"min"] setStringValue:@"200"];
            [ui save:nil];
        }
        if (step==9) {
            assert(table.numberOfRows==0);
            tabs.selectedSegment=1;
            [ui switchPage:tabs];
        }
        if (step==10) {
            assert(chooser.numberOfItems==4);
            [chooser selectItemAtIndex:1];
            [ui pick:chooser];
        }
        if (step==13) {
            assert(table.numberOfRows==2);
            NSSearchField *search=[ui valueForKey:@"search"];
            search.stringValue=@"xyzzy";
            [ui applyFilter];
            assert(table.numberOfRows==0);
            [panel close];
            [timer invalidate];
            [NSApp stop:nil];
            [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0
               timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];
        }
        if (getenv("LIBRARY_SNAPSHOTS") && (step==3 || step==5 || step==12)) {
            NSPanel *window=step==3 ? [ui valueForKey:@"editor"] : panel;
            NSView *view=window.contentView;
            CGImageRef (*capture)(CGRect,CGWindowListOption,CGWindowID,CGWindowImageOption)=dlsym(RTLD_DEFAULT,"CGWindowListCreateImage");
            CGImageRef image=capture?capture(CGRectNull,kCGWindowListOptionIncludingWindow,window.windowNumber,kCGWindowImageBoundsIgnoreFraming):NULL;
            NSBitmapImageRep *rep=nil;
            if (image) {
                rep=[[NSBitmapImageRep alloc] initWithCGImage:image];
                CGImageRelease(image);
            } else {
                rep=[view bitmapImageRepForCachingDisplayInRect:view.bounds];
                [view cacheDisplayInRect:view.bounds toBitmapImageRep:rep];
            }
            NSString *file=[NSString stringWithFormat:@"%s/panel-%d.png",getenv("LIBRARY_SNAPSHOTS"),step];
            [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:file atomically:YES];
        }
        step++;
    }];
    [NSApp run];
}

void test_library_ui(void) {
    @autoreleasepool {
        __block int64_t ident=0;
        dispatch_sync(libraryQueue(),^{
            flushChanges();
            assert(store && !atomic_load(&writeFailed));
            NSDictionary *rules=@{@"genre":@"house",@"min":@"130",@"max":@"150",@"key":@"8A",@"source":@"SoFTTSeek"};
            NSArray *songs=localTracks();
            assert(songs.count==3 && matchesTrack(songs[0],rules,@"ONE"));
            assert(!matchesTrack(songs[0],@{@"genre":@"House",@"max":@"128"},@""));
            assert(matchesTrack(songs[0],@{@"genre":@"House",@"max":@"128",@"any":@YES},@""));
            ident=saveCrate(0,@"Peak hour",rules);
            assert(ident && [savedCrates().firstObject[@"rules"] isEqual:rules]);
            assert(!saveCrate(0,@"peak HOUR",rules));
            assert(saveCrate(ident,@"Peak time",@{@"key":@"8A"})==ident);
            assert(savedCrates().count==1 && [savedCrates().firstObject[@"name"] isEqual:@"Peak time"]);
            NSArray *all=history(@"");
            assert(all.count==2 && history(currentSet).count==1 && sessions().count==1);
            assert([all[0][@"deck"] intValue]==4 && [all[1][@"deck"] intValue]==3);
            assert([csv(all) containsString:@"Test artist"]);
            assert([csv(@[@{@"title":@"=evil,\"a\""}]) containsString:@"\"'=evil,\"\"a\"\"\""]);
        });
        assert(startSet());
        dispatch_sync(libraryQueue(),^{ assert(history(currentSet).count==0); });
        dispatch_sync(libraryQueue(),^{assert(sessions().count==2 && removeCrate(ident) && !savedCrates().count);});
        if (getenv("SANGUINE_LIBRARY_UI")) exercisePanel();
    }
}
