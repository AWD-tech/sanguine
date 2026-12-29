#import <AppKit/AppKit.h>
#import <CommonCrypto/CommonDigest.h>
#import "fx_api.h"
#import "key_display.h"

// Only the main Blood window selects a display profile. Auxiliary panels can
// be on a different monitor. All callbacks and preference reads run on the UI thread.
static NSString *workspaceDisplay;
static BOOL displayChanged;
static void selectDisplay(NSScreen *screen) {
    NSNumber *number = screen.deviceDescription[@"NSScreenNumber"];
    if (!number) return;
    CFUUIDRef uuid = CGDisplayCreateUUIDFromDisplayID(number.unsignedIntValue);
    NSString *name = uuid ? CFBridgingRelease(CFUUIDCreateString(NULL, uuid)) : number.stringValue;
    if (uuid) CFRelease(uuid);
    if (![workspaceDisplay isEqual:name]) {
        workspaceDisplay = name;
        displayChanged = YES;
    }
}

int dj_display_changed(void) {
    BOOL changed = displayChanged;
    displayChanged = NO;
    return changed;
}

// Blood uses a transparent native toolbar to align the traffic lights. AppKit
// moves it to an opaque, separate window in fullscreen, above our Metal view.
void dj_configure_window(void) {
    dj_fx_init();
    NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
    selectDisplay(NSScreen.mainScreen);
    for (NSString *event in @[NSWindowDidChangeScreenNotification, NSWindowDidBecomeMainNotification]) {
        [center addObserverForName:event object:nil queue:nil usingBlock:^(NSNotification *note) {
            NSWindow *window = note.object;
            if ([window.toolbar.identifier isEqualToString:@"blood.unified"]) selectDisplay(window.screen);
        }];
    }
    __block NSToolbar *hiddenToolbar;
    [center addObserverForName:NSWindowWillEnterFullScreenNotification object:nil queue:nil
                    usingBlock:^(NSNotification *note) {
        NSToolbar *toolbar = [note.object toolbar];
        if (toolbar.visible && [toolbar.identifier isEqualToString:@"blood.unified"]) {
            hiddenToolbar = toolbar;
            toolbar.visible = NO;
        }
    }];
    void (^restore)(NSNotification *) = ^(NSNotification *note) {
        if (hiddenToolbar && [note.object toolbar] == hiddenToolbar) {
            hiddenToolbar.visible = YES;
            hiddenToolbar = nil;
        }
    };
    [center addObserverForName:NSWindowDidExitFullScreenNotification object:nil queue:nil usingBlock:restore];
    [center addObserverForName:@"BloodUiWindowDidFailToEnterFullScreenNotification" object:nil queue:nil usingBlock:restore];
}

// Called only on the updater's worker threads. Never wait on the UI or audio thread.
static NSData *fetch(NSURL *url, NSTimeInterval timeout) {
    if (!url) return nil;
    if (url.isFileURL) return [NSData dataWithContentsOfURL:url];
    if (![url.scheme isEqualToString:@"https"]) return nil;
    NSURLRequest *request = [NSURLRequest requestWithURL:url
        cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:timeout];
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    __block NSData *result;
    NSURLSessionDataTask *task = [NSURLSession.sharedSession dataTaskWithRequest:request
        completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
            if (!error && [(NSHTTPURLResponse *)response statusCode] == 200 &&
                [response.URL.scheme isEqualToString:@"https"]) result = data;
            dispatch_semaphore_signal(done);
        }];
    [task resume];
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    return result;
}

static BOOL matches(NSString *value, NSString *pattern) {
    return [value isKindOfClass:NSString.class] &&
        [value rangeOfString:pattern options:NSRegularExpressionSearch].location != NSNotFound;
}

bool dj_read_manifest(const char *source, char *version, size_t versionSize,
                      char *url, size_t urlSize, char *sha, size_t shaSize) {
    @autoreleasepool {
        NSData *data = fetch([NSURL URLWithString:@(source)], 8);
        if (!data || data.length > 65536) return false;
        NSDictionary *doc = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
        if (![doc isKindOfClass:NSDictionary.class]) return false;
        NSString *v = doc[@"version"], *digest = doc[@"sha256"];
        if (!matches(v, @"\\A[0-9]{1,6}\\.[0-9]{1,6}\\.[0-9]{1,6}\\z") ||
            !matches(digest, @"\\A[0-9a-fA-F]{64}\\z")) return false;
        NSString *asset = [NSString stringWithFormat:
            @"https://github.com/AWD-tech/sanguine/releases/download/v%@/Sanguine-macOS-arm64.zip", v];
        if (![asset isEqual:doc[@"url"]]) return false;
        return [v getCString:version maxLength:versionSize encoding:NSUTF8StringEncoding] &&
            [asset getCString:url maxLength:urlSize encoding:NSUTF8StringEncoding] &&
            [digest.lowercaseString getCString:sha maxLength:shaSize encoding:NSUTF8StringEncoding];
    }
}

static BOOL runTool(NSString *path, NSArray<NSString *> *arguments) {
    NSTask *task = [NSTask new];
    task.executableURL = [NSURL fileURLWithPath:path];
    task.arguments = arguments;
    if (![task launchAndReturnError:nil]) return NO;
    [task waitUntilExit];
    return task.terminationStatus == 0;
}

// Keep the outer directory intact. Dock bookmarks refer to its file ID,
// even when an entirely different bundle is put back at the same path.
const char *dj_install_update(const char *url, const char *version, const char *sha) {
    @autoreleasepool {
        NSURL *app = NSBundle.mainBundle.bundleURL;
        if (![NSBundle.mainBundle.bundleIdentifier isEqual:@"dev.blood.sanguine"] ||
            ![app.pathExtension isEqual:@"app"]) return "Install Sanguine in Applications first";
        NSData *zip = fetch([NSURL URLWithString:@(url)], 60);
        if (!zip.length || zip.length > UINT32_MAX) return "OTA download failed";
        unsigned char hash[CC_SHA256_DIGEST_LENGTH];
        CC_SHA256(zip.bytes, (CC_LONG)zip.length, hash);
        NSMutableString *digest = [NSMutableString string];
        for (size_t i = 0; i < sizeof(hash); ++i) [digest appendFormat:@"%02x", hash[i]];
        if (![digest isEqualToString:@(sha)]) return "OTA SHA-256 mismatch";

        NSFileManager *fm = NSFileManager.defaultManager;
        NSURL *stage = [fm URLForDirectory:NSItemReplacementDirectory inDomain:NSUserDomainMask
                         appropriateForURL:app create:YES error:nil];
        if (!stage) return "Cannot stage update on this disk";
        NSURL *archive = [stage URLByAppendingPathComponent:@"update.zip"];
        NSURL *candidate = [stage URLByAppendingPathComponent:@"Sanguine.app"];
        BOOL handedOff = NO;
        @try {
            if (![zip writeToURL:archive atomically:YES] ||
                !runTool(@"/usr/bin/ditto", @[@"-xk", archive.path, stage.path]))
                return "OTA archive invalid";
            NSBundle *bundle = [NSBundle bundleWithURL:candidate];
            if (![bundle.bundleIdentifier isEqual:NSBundle.mainBundle.bundleIdentifier] ||
                ![bundle.infoDictionary[@"CFBundleShortVersionString"] isEqual:@(version)] ||
                ![fm isExecutableFileAtPath:bundle.executablePath] ||
                !runTool(@"/usr/bin/codesign", @[@"--verify", @"--deep", @"--strict", candidate.path]))
                return "OTA app verification failed";
            NSURL *installed = [app URLByAppendingPathComponent:@"Contents"];
            NSURL *incoming = [candidate URLByAppendingPathComponent:@"Contents"];
            NSURL *helper = [stage URLByAppendingPathComponent:@"SanguineRelaunch"];
            NSURL *source = [installed URLByAppendingPathComponent:@"Helpers/SanguineRelaunch"];
            if (![fm copyItemAtURL:source toURL:helper error:nil])
                return "Cannot prepare Sanguine relaunch";
            [fm removeItemAtURL:archive error:nil];

            NSTask *task = [NSTask new];
            task.executableURL = helper;
            NSNumber *oldID = [fm attributesOfItemAtPath:installed.path error:nil][NSFileSystemFileNumber];
            NSNumber *newID = [fm attributesOfItemAtPath:incoming.path error:nil][NSFileSystemFileNumber];
            if (!oldID || !newID) return "Cannot identify update folders";
            task.arguments = @[@(getpid()).stringValue, app.path, oldID.stringValue, newID.stringValue];
            if (renamex_np(incoming.fileSystemRepresentation, installed.fileSystemRepresentation, RENAME_SWAP))
                return "Cannot replace Sanguine here. Check folder permissions.";
            // Verify the assembled app too, before giving the helper ownership
            // of the previous Contents and exiting the current process.
            if (!runTool(@"/usr/bin/codesign", @[@"--verify", @"--deep", @"--strict", app.path]) ||
                ![task launchAndReturnError:nil]) {
                if (renamex_np(incoming.fileSystemRepresentation, installed.fileSystemRepresentation, RENAME_SWAP)) {
                    handedOff = YES; // Preserve the backup for manual recovery.
                    return "Update failed. Previous version kept in staging.";
                }
                return "Update failed. Previous version restored.";
            }
            handedOff = YES;
            return NULL;
        } @finally {
            if (!handedOff) [fm removeItemAtURL:stage error:nil];
        }
    }
}

#import "fx_panel.h"
#import "mix_panel.h"

// Store only small, bounded UI preferences. Audio state is session-only.
static NSString *workflowPref(int index) {
    NSString *key = [NSString stringWithFormat:@"Sanguine.Workspace.%d",index];
    if (!workspaceDisplay || (index > 2 && index != 7)) return key;
    return [key stringByAppendingFormat:@".%@", workspaceDisplay];
}
int dj_pref_read(int index) {
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    NSString *key = workflowPref(index);
    // Migrate existing panel sizes to the first display only.
    if (index >= 0 && index <= 2 && workspaceDisplay && ![defaults objectForKey:key]) {
        NSString *legacy = [NSString stringWithFormat:@"Sanguine.Workspace.%d", index];
        NSNumber *value = [defaults objectForKey:legacy];
        if (value) {
            [defaults setObject:value forKey:key];
            [defaults removeObjectForKey:legacy];
        }
    }
    return (int)[defaults integerForKey:key];
}
void dj_pref_write(int index,int value) {
    [NSUserDefaults.standardUserDefaults setInteger:value forKey:workflowPref(index)];
    if (index==3) [NSNotificationCenter.defaultCenter postNotificationName:SGKeyFormatChanged object:nil];
}

#import "sections_panel.h"

#import "live_panel.h"
