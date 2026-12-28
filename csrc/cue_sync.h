// Included in library.m. SQLite work stays on libraryQueue. Only the separate
// worker touches the chosen folder. The audio callback never waits for either.
static dispatch_source_t cueTimer;
static NSString *cueRoot, *cuePeer, *cueStatus;
static _Atomic uint64_t cueEpoch;
static BOOL cueRunning;
enum { CueLimit=50000, CueFileLimit=12*1024*1024 };

static dispatch_queue_t cueWorker(void) {
    static dispatch_queue_t worker;
    static dispatch_once_t once;
    dispatch_once(&once,^{ worker=dispatch_queue_create("dev.blood.sanguine.cues",DISPATCH_QUEUE_SERIAL); });
    return worker;
}

// Each row contains only the audio fingerprint, slot, frame pair, slot
// revision and originating installation UUID. Clears are ordinary tombstones.
static BOOL cueValid(NSArray *r) {
    if (![r isKindOfClass:NSArray.class] || r.count!=6 ||
        ![r[0] isKindOfClass:NSString.class] || [r[0] length]!=64 ||
        ![r[5] isKindOfClass:NSString.class] || ![[NSUUID alloc] initWithUUIDString:r[5]]) return NO;
    static NSCharacterSet *invalid;
    static dispatch_once_t once;
    dispatch_once(&once,^{ invalid=[NSCharacterSet characterSetWithCharactersInString:@"0123456789abcdef"].invertedSet; });
    if ([r[0] rangeOfCharacterFromSet:invalid].location!=NSNotFound) return NO;
    for (int i=1;i<=4;i++) if (![r[i] isKindOfClass:NSNumber.class] || !isfinite([r[i] doubleValue])) return NO;
    double version=[r[4] doubleValue], a=[r[2] doubleValue], b=[r[3] doubleValue];
    if (version<1 || version>1e12 || floor(version)!=version || a>1e12 || b>1e12) return NO;
    int slot=[r[1] intValue];
    if ([r[1] doubleValue]!=slot) return NO;
    if ((slot>=LIB_HOT && slot<LIB_LOOP) || slot==LIB_MAIN) return (a==-1 || a>=0) && b==0;
    return slot>=LIB_LOOP && slot<LIB_LAST && a>=0 && ((a==0 && b==0) || b>a+400);
}
static NSString *cueKey(NSArray *r) {
    return [NSString stringWithFormat:@"%@-%d",r[0],[r[1] intValue]];
}
static BOOL cueLater(NSArray *r,NSArray *old) {
    if (!old) return YES;
    NSComparisonResult c=[r[4] compare:old[4]];
    return c==NSOrderedDescending || (c==NSOrderedSame && [r[5] compare:old[5]]==NSOrderedDescending);
}

static NSDictionary *cueReadFolder(NSString *folder,NSString *peer) {
    NSFileManager *fm=NSFileManager.defaultManager;
    NSString *parent=folder.stringByDeletingLastPathComponent;
    BOOL directory=NO;
    if (![fm fileExistsAtPath:parent isDirectory:&directory] || !directory) return nil;
    if (![fm fileExistsAtPath:folder] &&
        ![fm createDirectoryAtPath:folder withIntermediateDirectories:NO attributes:nil error:nil]) return nil;
    if (![[fm attributesOfItemAtPath:folder error:nil].fileType isEqual:NSFileTypeDirectory]) return nil;
    NSArray *files=[fm contentsOfDirectoryAtPath:folder error:nil];
    if (!files) return nil;
    NSMutableDictionary *all=[NSMutableDictionary dictionary];
    for (NSString *file in files) @autoreleasepool {
        if (![file.pathExtension isEqual:@"json"] || ![[NSUUID alloc] initWithUUIDString:file.stringByDeletingPathExtension]) continue;
        NSString *path=[folder stringByAppendingPathComponent:file];
        NSDictionary *attributes=[fm attributesOfItemAtPath:path error:nil];
        if (![attributes.fileType isEqual:NSFileTypeRegular] || attributes.fileSize>CueFileLimit) return nil;
        if ([file.stringByDeletingPathExtension isEqual:peer]) continue;
        NSData *bytes=[NSData dataWithContentsOfFile:path options:NSDataReadingUncached error:nil];
        if (!bytes || bytes.length>CueFileLimit) return nil;
        NSArray *rows=[NSJSONSerialization JSONObjectWithData:bytes options:0 error:nil];
        if (![rows isKindOfClass:NSArray.class] || rows.count>CueLimit) return nil;
        for (NSArray *r in rows) {
            if (!cueValid(r)) return nil;
            NSString *key=cueKey(r);
            if (cueLater(r,all[key])) all[key]=r;
            if (all.count>CueLimit) return nil;
        }
    }
    return all;
}
static BOOL cuePublish(NSString *folder,NSString *peer,NSArray *rows) {
    NSString *path=[folder stringByAppendingPathComponent:[peer stringByAppendingPathExtension:@"json"]];
    NSData *bytes=[NSJSONSerialization dataWithJSONObject:rows options:0 error:nil];
    if (!bytes || bytes.length>CueFileLimit) return NO;
    if ([[NSData dataWithContentsOfFile:path] isEqual:bytes]) return YES;
    return [bytes writeToFile:path options:NSDataWritingAtomic error:nil];
}

static BOOL cueExec(const char *sql) {
    return store && sqlite3_exec(store,sql,NULL,NULL,NULL)==SQLITE_OK;
}
static BOOL cueWrite(sqlite3_stmt *s,NSArray *r) {
    if (!s) return NO;
    sqlite3_reset(s);
    bindText(s,1,r[0]);
    sqlite3_bind_int(s,2,[r[1] intValue]);
    sqlite3_bind_double(s,3,[r[2] doubleValue]);
    sqlite3_bind_double(s,4,[r[3] doubleValue]);
    if (sqlite3_bind_parameter_count(s)==6) {
        sqlite3_bind_int64(s,5,[r[4] longLongValue]);
        bindText(s,6,r[5]);
    }
    return sqlite3_step(s)==SQLITE_DONE;
}

// The local marker and its clock change together. A local edit since the
// last merge advances only that slot. Concurrent equal revisions use UUID
// order, independent of clock skew. Retain overwritten local values for undo.
static NSArray *cueMerge(NSDictionary *incoming,int *imported) {
    if (!incoming || !cuePeer || !cueExec("BEGIN IMMEDIATE")) return nil;
    NSMutableDictionary *rows=[NSMutableDictionary dictionary];
    sqlite3_stmt *q=prepare("SELECT m.audio,m.item,m.a,m.b,c.version,c.peer,c.a,c.b FROM markers m "
        "LEFT JOIN cue_clock c ON c.audio=m.audio AND c.item=m.item WHERE m.item<16 OR m.item=18");
    sqlite3_stmt *clock=prepare("INSERT OR REPLACE INTO cue_clock(audio,item,a,b,version,peer) VALUES(?,?,?,?,?,?)");
    sqlite3_stmt *marker=prepare("INSERT OR REPLACE INTO markers(audio,item,a,b) VALUES(?,?,?,?)");
    sqlite3_stmt *backup=prepare("INSERT OR REPLACE INTO cue_undo(audio,item,a,b,version,peer) VALUES(?,?,?,?,?,?)");
    BOOL ok=q && clock && marker && backup, saved=NO;
    int rc=SQLITE_ERROR, count=0;
    NSMutableArray *local=[NSMutableArray array];
    while (ok && (rc=sqlite3_step(q))==SQLITE_ROW) {
        double a=sqlite3_column_double(q,2), b=sqlite3_column_double(q,3);
        int64_t v=sqlite3_column_int64(q,4);
        BOOL changed=!v || a!=sqlite3_column_double(q,6) || b!=sqlite3_column_double(q,7);
        NSArray *r=@[column(q,0),@(sqlite3_column_int(q,1)),@(a),@(b),@(v+changed),changed?cuePeer:column(q,5)];
        if (!cueValid(r)) continue;
        rows[cueKey(r)]=r;
        if (changed) [local addObject:r];
        if (rows.count>CueLimit) ok=NO;
    }
    sqlite3_finalize(q);
    ok=ok && rc==SQLITE_DONE;
    for (NSArray *r in local) if (ok) ok=cueWrite(clock,r);
    for (NSString *key in incoming) {
        NSArray *r=incoming[key], *prev=rows[key];
        if (!ok || !cueLater(r,prev)) continue;
        BOOL differs=!prev || ![prev[2] isEqual:r[2]] || ![prev[3] isEqual:r[3]];
        if (prev && differs) {
            if (!saved) ok=cueExec("DELETE FROM cue_undo");
            saved=YES;
            ok=ok && cueWrite(backup,@[r[0],r[1],prev[2],prev[3],r[4],r[5]]);
        }
        ok=ok && cueWrite(clock,r) && (!differs || cueWrite(marker,r));
        rows[key]=r;
        if (differs) count++;
        if (rows.count>CueLimit) ok=NO;
    }
    sqlite3_finalize(clock); sqlite3_finalize(marker); sqlite3_finalize(backup);
    if (!ok || !cueExec("COMMIT")) { cueExec("ROLLBACK"); return nil; }
    if (imported) *imported=count;
    if (count) atomic_fetch_add(&revision,1);
    return [rows objectsForKeys:[rows.allKeys sortedArrayUsingSelector:@selector(compare:)] notFoundMarker:NSNull.null];
}

static int cueUndo(void) {
    flushChanges();
    if (atomic_load(&writeFailed) || !cueExec("BEGIN IMMEDIATE")) return -1;
    // Keep local edits and newer incoming values made since this batch.
    BOOL ok=cueExec("INSERT OR REPLACE INTO markers(audio,item,a,b) "
        "SELECT u.audio,u.item,u.a,u.b FROM cue_undo u JOIN cue_clock c USING(audio,item) "
        "JOIN markers m USING(audio,item) WHERE u.version=c.version AND u.peer=c.peer AND m.a=c.a AND m.b=c.b");
    int count=sqlite3_changes(store);
    if (!ok || !cueExec("DELETE FROM cue_undo;COMMIT")) { cueExec("ROLLBACK"); return -1; }
    if (count) atomic_fetch_add(&revision,1);
    return count;
}

static void cueRun(void) {
    if (!store || !cueRoot || !cuePeer || cueRunning) return;
    cueRunning=YES;
    cueStatus=@"Checking shared cues…";
    uint64_t epoch=atomic_load(&cueEpoch);
    NSString *folder=[cueRoot stringByAppendingPathComponent:@"Sanguine Cues v1"], *peer=cuePeer;
    dispatch_async(cueWorker(),^{ @autoreleasepool {
        NSDictionary *incoming=cueReadFolder(folder,peer);
        dispatch_async(libraryQueue(),^{
            if (epoch!=atomic_load(&cueEpoch)) return;
            flushChanges();
            int count=0;
            NSArray *rows=atomic_load(&writeFailed)?nil:cueMerge(incoming,&count);
            if (!rows) {
                cueRunning=NO;
                cueStatus=incoming?@"Sync paused. Check the library and available space.":@"Sync paused. Check folder access and downloaded cue files.";
                return;
            }
            dispatch_async(cueWorker(),^{ @autoreleasepool {
                BOOL sent=epoch==atomic_load(&cueEpoch) && cuePublish(folder,peer,rows);
                dispatch_async(libraryQueue(),^{
                    if (epoch!=atomic_load(&cueEpoch)) return;
                    cueRunning=NO;
                    cueStatus=sent?[NSString stringWithFormat:@"Synced %lu slots  ·  %d received  ·  %@",
                        (unsigned long)rows.count,count,[NSDateFormatter localizedStringFromDate:NSDate.date dateStyle:NSDateFormatterNoStyle timeStyle:NSDateFormatterMediumStyle]]:
                        @"Couldn’t write the shared file. Check folder permissions.";
                });
            }});
        });
    }});
}
static void cueStop(void) {
    atomic_fetch_add(&cueEpoch,1);
    if (cueTimer) { dispatch_source_cancel(cueTimer); cueTimer=nil; }
    cueRunning=NO; cueRoot=nil; cuePeer=nil;
}
static void cueStart(void) {
    cueStop();
    cueStatus=@"Sync is off. Choose the same shared folder on each Mac.";
    if (!cueExec("CREATE TABLE IF NOT EXISTS cue_config(id INTEGER PRIMARY KEY, peer TEXT, folder TEXT);"
        "CREATE TABLE IF NOT EXISTS cue_clock(audio TEXT,item INTEGER,a REAL,b REAL,version INTEGER,peer TEXT,PRIMARY KEY(audio,item));"
        "CREATE TABLE IF NOT EXISTS cue_undo(audio TEXT,item INTEGER,a REAL,b REAL,version INTEGER,peer TEXT,PRIMARY KEY(audio,item));")) {
        cueStatus=@"Unable to open cue settings."; return;
    }
    sqlite3_stmt *s=prepare("SELECT peer,folder FROM cue_config WHERE id=1");
    if (s && sqlite3_step(s)==SQLITE_ROW) {
        cuePeer=column(s,0); cueRoot=column(s,1);
    }
    sqlite3_finalize(s);
    if (![[NSUUID alloc] initWithUUIDString:cuePeer?:@""]) cuePeer=NSUUID.UUID.UUIDString;
    if (!cueRoot.length || !cueRoot.isAbsolutePath) { cueRoot=nil; return; }
    cueTimer=dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER,0,0,libraryQueue());
    dispatch_source_set_timer(cueTimer,DISPATCH_TIME_NOW,30*NSEC_PER_SEC,2*NSEC_PER_SEC);
    dispatch_source_set_event_handler(cueTimer,^{ @autoreleasepool { cueRun(); } });
    dispatch_resume(cueTimer);
}
static void cueChoose(NSString *path) {
    sqlite3_stmt *s=prepare("INSERT OR REPLACE INTO cue_config(id,peer,folder) VALUES(1,?,?)");
    if (!s) { cueStatus=@"Library unavailable."; return; }
    bindText(s,1,cuePeer?:NSUUID.UUID.UUIDString);
    bindText(s,2,path?:@"");
    BOOL ok=sqlite3_step(s)==SQLITE_DONE;
    sqlite3_finalize(s);
    if (ok) cueStart(); else cueStatus=@"Couldn’t save sync settings.";
}

@interface SGCuePanel : NSObject <NSWindowDelegate> {
    NSPanel *panel;
    NSTimer *timer;
    NSTextField *folder, *status;
    NSButton *sync, *off, *undo;
}
@end
@implementation SGCuePanel
- (void)refresh {
    dispatch_async(libraryQueue(),^{
        NSString *root=cueRoot, *msg=cueStatus;
        BOOL busy=cueRunning;
        sqlite3_stmt *s=prepare("SELECT 1 FROM cue_undo LIMIT 1");
        BOOL saved=s && sqlite3_step(s)==SQLITE_ROW;
        sqlite3_finalize(s);
        dispatch_async(dispatch_get_main_queue(),^{
            self->folder.stringValue=root?:@"No shared folder selected";
            self->folder.toolTip=root;
            self->status.stringValue=msg?:@"Library unavailable.";
            self->off.enabled=root!=nil;
            self->sync.enabled=root && !busy;
            self->undo.enabled=saved && !busy;
        });
    });
}
- (void)action:(NSButton *)b {
    if (b.tag==0) {
        NSOpenPanel *picker=NSOpenPanel.openPanel;
        picker.canChooseFiles=NO; picker.canChooseDirectories=YES; picker.canCreateDirectories=YES;
        picker.prompt=@"Enable Sync";
        picker.message=@"Choose a trusted folder shared between your Macs. Cue and saved loop positions will merge automatically.";
        [picker beginSheetModalForWindow:panel completionHandler:^(NSModalResponse result){
            if (result!=NSModalResponseOK) return;
            NSString *path=picker.URL.path;
            if (path.isAbsolutePath) dispatch_async(libraryQueue(),^{ cueChoose(path); });
        }];
    } else {
        NSInteger tag=b.tag;
        dispatch_async(libraryQueue(),^{
            if (tag==1) cueRun();
            else if (tag==2 && !cueRunning) {
                int count=cueUndo();
                cueStatus=count<0?@"Unable to restore previous values.":[NSString stringWithFormat:@"Restored %d previous values. Newer edits kept.",count];
            } else if (tag==3) cueChoose(nil);
        });
    }
}
- (void)show {
    if (!panel) {
        panel=[[NSPanel alloc] initWithContentRect:NSMakeRect(0,0,570,238)
            styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable backing:NSBackingStoreBuffered defer:NO];
        panel.delegate=self; panel.releasedWhenClosed=NO;
        panel.title=@"Sanguine · Cue Sync";
        panel.collectionBehavior=NSWindowCollectionBehaviorFullScreenAuxiliary;
        NSTextField *detail=[NSTextField wrappingLabelWithString:
            @"Sync main cues, hot cues and saved loops every 30 seconds through a trusted shared folder. Files contain audio IDs and marker positions. Audio and paths stay on this Mac. Reload a track to use received changes."];
        detail.frame=NSMakeRect(21,149,528,69);
        [panel.contentView addSubview:detail];
        folder=[NSTextField labelWithString:@""];
        folder.frame=NSMakeRect(21,124,528,22);
        folder.lineBreakMode=NSLineBreakByTruncatingMiddle;
        folder.font=[NSFont boldSystemFontOfSize:13];
        [panel.contentView addSubview:folder];
        status=[NSTextField labelWithString:@""];
        status.frame=NSMakeRect(21,94,528,22);
        [panel.contentView addSubview:status];
        NSArray *titles=@[@"Choose folder…",@"Sync now",@"Undo replacements",@"Turn off"];
        int x[]={17,157,267,447,553};
        for (int i=0;i<4;i++) {
            NSButton *b=[NSButton buttonWithTitle:titles[i] target:self action:@selector(action:)];
            b.frame=NSMakeRect(x[i],54,x[i+1]-x[i],33);
            b.tag=i; b.enabled=!i;
            if (i==1) sync=b; else if (i==2) undo=b; else if (i==3) off=b;
            [panel.contentView addSubview:b];
        }
        undo.toolTip=@"Restore local values replaced in the last incoming batch. More recent edits are kept.";
        NSTextField *notice=[NSTextField labelWithString:@"Turning sync off leaves existing files in the shared folder."];
        notice.frame=NSMakeRect(21,19,528,22);
        [panel.contentView addSubview:notice];
        [panel center];
    }
    [self refresh];
    [panel makeKeyAndOrderFront:nil];
    if (!timer) timer=[NSTimer scheduledTimerWithTimeInterval:.5 repeats:YES block:^(NSTimer *t){ [self refresh]; }];
}
- (void)windowWillClose:(NSNotification *)n { [timer invalidate]; timer=nil; }
@end
void dj_open_cue_sync(void) {
    static SGCuePanel *ui;
    if (!ui) ui=[SGCuePanel new];
    [ui show];
}
