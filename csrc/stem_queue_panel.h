// One list for multi-select preparation. Model and progress belong to a job,
// so changing FX + Key never changes an already queued track.
#import <stdatomic.h>

static NSString *stemQualityName(int quality) {
    return @[@"Standard",@"High Quality",@"HTDemucs FT"][(unsigned)quality<=STEM_FINE_TUNED?quality:0];
}

static NSString *stemFailure(int code) {
    switch (code) {
        case STEM_STORAGE: return @"Free disk space and retry. FT setup requires 2 GB.";
        case STEM_LENGTH: return @"Track exceeds eight minutes.";
        case STEM_UNSUPPORTED: return @"Requires macOS 13 or later.";
        case STEM_DOWNLOAD: return @"Download failed. Check the connection.";
        case STEM_FILE: return @"Couldn’t open the local file.";
        case STEM_MEMORY: return @"Insufficient memory.";
        default: return @"Couldn’t separate. Try Standard in FX + Key.";
    }
}

@interface DJStemQueuePanel : NSObject {
    NSPanel *panel;
    NSProgressIndicator *bar;
    NSTextField *track,*details,*counts;
    NSButton *stop;
    NSMutableOrderedSet<NSString *> *paths;
    int quality,done,failed;
    NSString *lastError;
    _Atomic(bool) stopped;
}
- (BOOL)add:(NSString *)path;
- (int)update:(int)status;
@end

static int queueProgress(void *ptr,int status) {
    return [(__bridge DJStemQueuePanel *)ptr update:status];
}

@implementation DJStemQueuePanel
- (instancetype)init {
    if (!(self=[super init])) return nil;
    paths=[NSMutableOrderedSet orderedSet];
    panel=[[NSPanel alloc] initWithContentRect:NSMakeRect(0,0,480,148)
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskNonactivatingPanel
        backing:NSBackingStoreBuffered defer:NO];
    panel.releasedWhenClosed=NO;
    panel.title=@"Sanguine · Prepare Stems";
    panel.floatingPanel=YES;
    panel.collectionBehavior=NSWindowCollectionBehaviorFullScreenAuxiliary;
    track=[NSTextField labelWithString:@""];
    details=[NSTextField labelWithString:@""];
    counts=[NSTextField labelWithString:@""];
    track.font=[NSFont boldSystemFontOfSize:14];
    track.frame=NSMakeRect(20,108,440,24);
    details.frame=NSMakeRect(20,82,440,22);
    counts.frame=NSMakeRect(20,21,340,22);
    bar=[[NSProgressIndicator alloc] initWithFrame:NSMakeRect(20,54,440,18)];
    bar.indeterminate=NO;
    stop=[NSButton buttonWithTitle:@"Stop" target:self action:@selector(cancel:)];
    stop.frame=NSMakeRect(365,14,100,32);
    for (NSView *view in @[track,details,counts,bar,stop]) [panel.contentView addSubview:view];
    [panel center];
    return self;
}
- (void)cancel:(id)sender {
    if (!paths.count) { [panel close]; return; }
    atomic_store(&stopped,true);
    stop.enabled=NO;
    details.stringValue=@"Stopping after the current step…";
}
- (int)update:(int)status {
    if (atomic_load(&stopped)) return 0;
    dispatch_async(dispatch_get_main_queue(),^{
        if (atomic_load(&self->stopped)) return;
        self->details.stringValue=status==STEM_FETCHING ? @"Downloading model…" :
            status==STEM_STARTING ? @"Reading track and checking cache…" :
            [NSString stringWithFormat:@"Separating · %d%%",status];
        self->bar.doubleValue=status>100 ? 0 : status;
    });
    return 1;
}
- (void)refresh {
    counts.stringValue=[NSString stringWithFormat:@"%d ready  ·  %d failed  ·  %lu remaining",done,failed,(unsigned long)paths.count];
}
- (void)next {
    [self refresh];
    if (!paths.count) {
        track.stringValue=atomic_load(&stopped) ? @"Preparation stopped" : @"Preparation finished";
        details.stringValue=lastError ?: @"Prepared tracks will use saved stems on their next load.";
        bar.doubleValue=atomic_load(&stopped)?0:100;
        stop.enabled=YES;
        stop.title=@"Done";
        return;
    }
    NSString *path=paths.firstObject;
    track.stringValue=[NSString stringWithFormat:@"%@ · %@",stemQualityName(quality),path.lastPathComponent];
    details.stringValue=@"Queued…";
    bar.doubleValue=0;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{
        int status=dj_stem_cache_file(path.fileSystemRepresentation,self->quality,queueProgress,(__bridge void *)self);
        dispatch_async(dispatch_get_main_queue(),^{
            [self->paths removeObject:path];
            if (status==100) self->done++;
            else if (!atomic_load(&self->stopped)) {
                self->failed++;
                self->lastError=stemFailure(status);
            }
            if (atomic_load(&self->stopped)) [self->paths removeAllObjects];
            [self next];
        });
    });
}
- (BOOL)add:(NSString *)path {
    BOOL start=!paths.count;
    if (!start && atomic_load(&stopped)) return NO;
    [paths addObject:path];
    if (start) {
        quality=dj_stem_quality();
        done=failed=0;
        lastError=nil;
        stop.title=@"Stop";
        atomic_store(&stopped,false);
        [self next];
    } else [self refresh];
    [panel orderFront:nil];
    return YES;
}
@end

int dj_stem_prepare_path(const char *path) {
    if (!NSThread.isMainThread || !path || path[0]!='/') return 0;
    NSString *file=[NSString stringWithUTF8String:path];
    if (!file) return 0;
    static DJStemQueuePanel *queue;
    if (!queue) queue=[DJStemQueuePanel new];
    return [queue add:file];
}
