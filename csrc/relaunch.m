// A headless process, copied into the private replacement directory by the
// updater. The old app exits immediately after starting us. LaunchServices
// can then open the same path normally, without forcing a second instance.
#import <Foundation/Foundation.h>
#import <unistd.h>
#import <signal.h>
#import <mach-o/dyld.h>

static BOOL openApp(NSString *path) {
    NSTask *task = [NSTask new];
    task.executableURL = [NSURL fileURLWithPath:@"/usr/bin/open"];
    task.arguments = @[path];
    if (![task launchAndReturnError:nil]) return NO;
    [task waitUntilExit];
    return task.terminationStatus == 0;
}

int main(int argc, const char **argv) {
    @autoreleasepool {
        if (argc != 5) return 1;
        pid_t parent = [@(argv[1]) intValue];
        NSString *app = @(argv[2]);
        char exe[PATH_MAX];
        uint32_t size = sizeof(exe);
        if (parent <= 1 || !app.isAbsolutePath || ![app.pathExtension isEqual:@"app"] ||
            _NSGetExecutablePath(exe, &size) != 0) return 1;
        NSString *stage = @(exe).stringByDeletingLastPathComponent;
        NSString *backup = [stage stringByAppendingPathComponent:@"Sanguine.app"];
        NSString *old = [backup stringByAppendingPathComponent:@"Contents"];
        NSString *installed = [app stringByAppendingPathComponent:@"Contents"];
        NSFileManager *fm = NSFileManager.defaultManager;

        // Never launch on a timeout while the original is still alive.
        for (int i = 0; i < 300 && kill(parent, 0) == 0; i++) usleep(100000);
        if (kill(parent, 0) == 0 || errno != ESRCH) return 1;
        // Only touch the exact directories exchanged by this update.
        NSNumber *oldID = [fm attributesOfItemAtPath:old error:nil][NSFileSystemFileNumber];
        NSNumber *newID = [fm attributesOfItemAtPath:installed error:nil][NSFileSystemFileNumber];
        if (![oldID.stringValue isEqual:@(argv[3])] || ![newID.stringValue isEqual:@(argv[4])] ||
            [oldID isEqual:newID]) return 1;
        if (!openApp(app)) {
            if (renamex_np(old.fileSystemRepresentation, installed.fileSystemRepresentation, RENAME_SWAP))
                return 1; // Leave the old bundle available if rollback fails.
            openApp(app);
        }
        [fm removeItemAtPath:backup error:nil];
        unlink(exe);
        rmdir(stage.fileSystemRepresentation);
        return 0;
    }
}
