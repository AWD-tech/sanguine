// Run inside the signed build with two local files and a temporary home.
#import <AppKit/AppKit.h>
extern int dj_deck_has_track(int), dj_deck_is_loading(int), dj_lib_count(void);
extern void dj_deck_load_file(int,const char *,const char *,const char *,const char *);
__attribute__((constructor)) static void test(void) {
    unsetenv("DYLD_INSERT_LIBRARIES");
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSTimer scheduledTimerWithTimeInterval:0.1 repeats:YES block:^(NSTimer *timer){
            static int n=0,seen=0;
            if(++n>150)exit(2);
            if(!NSApp.windows.count || dj_lib_count()<2)return;
            ++seen;
            for(int i=0;i<4;i++) if(seen<=20 && (dj_deck_has_track(i)||dj_deck_is_loading(i))){
                NSLog(@"FAIL deck populated without a user request");exit(1);
            }
            if(seen==20) {
                NSLog(@"PASS all four decks empty with %d library tracks",dj_lib_count());
                NSString *path = [@(getenv("HOME")) stringByAppendingPathComponent:@"Music/a.wav"];
                dj_deck_load_file(1,path.fileSystemRepresentation,"Test","Test","Test");
            }
            if(seen>20 && dj_deck_has_track(1)){
                for(int i=0;i<4;i++) if(i!=1 && (dj_deck_has_track(i) || dj_deck_is_loading(i))) exit(1);
                NSLog(@"PASS explicit load on deck 2 only");exit(0);
            }
        }];
    });
}
