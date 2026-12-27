#import <Foundation/Foundation.h>
#import <unistd.h>
#import <sys/stat.h>

extern const char *dj_install_update(const char *, const char *, const char *);

int main(int argc, char **argv) {
    @autoreleasepool {
        NSBundle *app = NSBundle.mainBundle;
        NSString *directory = app.bundlePath.stringByDeletingLastPathComponent;
        NSString *marker = [directory stringByAppendingPathComponent:@"relaunches"];
        if (argc != 4) {
            // Opened by LaunchServices. Report every launch, including duplicates.
            FILE *out = fopen(marker.fileSystemRepresentation, "a");
            if (!out) return 1;
            fprintf(out, "%s\n", [app.infoDictionary[@"CFBundleShortVersionString"] UTF8String]);
            fclose(out);
            return 0;
        }
        NSData *bookmark = [app.bundleURL bookmarkDataWithOptions:0 includingResourceValuesForKeys:nil
                                             relativeToURL:nil error:nil];
        if (!bookmark) return 8;
        NSString *source = [NSURL fileURLWithPath:@(argv[1])].absoluteString;
        const char *error = dj_install_update(source.UTF8String, argv[2], "wrong");
        if (!error || !strstr(error, "mismatch")) return 2;
        error = dj_install_update(source.UTF8String, "0.0.99", argv[3]);
        if (!error || !strstr(error, "verification failed")) return 3;
        // Force the post-swap helper launch to fail and check rollback.
        NSString *helper = [app.bundlePath stringByAppendingPathComponent:@"Contents/Helpers/SanguineRelaunch"];
        struct stat before, after;
        if (stat(helper.fileSystemRepresentation, &before) || chmod(helper.fileSystemRepresentation, 0644)) return 6;
        error = dj_install_update(source.UTF8String, argv[2], argv[3]);
        if (!error || !strstr(error, "restored") || stat(helper.fileSystemRepresentation, &after) ||
            before.st_ino != after.st_ino || chmod(helper.fileSystemRepresentation, 0755)) return 7;
        error = dj_install_update(source.UTF8String, argv[2], argv[3]);
        if (error) { fprintf(stderr, "%s\n", error); return 4; }
        BOOL stale = YES;
        NSURL *resolved = [NSURL URLByResolvingBookmarkData:bookmark options:NSURLBookmarkResolutionWithoutUI
                                            relativeToURL:nil bookmarkDataIsStale:&stale error:nil];
        NSLog(@"bookmark %@ resolved %@ stale %d",app.bundlePath,resolved.path,stale);
        if (stale || ![resolved.URLByResolvingSymlinksInPath.path isEqual:app.bundleURL.URLByResolvingSymlinksInPath.path]) return 9;
        // The helper must not launch anything until this process exits.
        usleep(600000);
        if (!access(marker.fileSystemRepresentation, F_OK)) return 5;
        _exit(0);
    }
}
