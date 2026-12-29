#import <AppKit/AppKit.h>
#import <sqlite3.h>
#import <stdatomic.h>
#import "library.h"
#import "key_display.h"

extern uint64_t dj_lib_gen(void);
extern int dj_deck_is_playing(int),dj_deck_is_loading(int);
extern void dj_deck_load_file(int,const char *,const char *,const char *,const char *);

// All database activity (including marker recall on a loader thread) is
// serialized here. The timer does not run in the audio or UI run loop.
static sqlite3 *store;
static dispatch_source_t flushTimer;
static NSString *currentSet;
static _Atomic uint64_t revision;
static _Atomic bool writeFailed;

static dispatch_queue_t libraryQueue(void) {
    static dispatch_queue_t queue;
    static dispatch_once_t once;
    dispatch_once(&once,^{ queue=dispatch_queue_create("dev.blood.sanguine.library",DISPATCH_QUEUE_SERIAL); });
    return queue;
}

static sqlite3_stmt *prepare(const char *sql) {
    sqlite3_stmt *stmt=NULL;
    if (store && sqlite3_prepare_v2(store,sql,-1,&stmt,NULL)==SQLITE_OK) return stmt;
    return NULL;
}

static NSString *column(sqlite3_stmt *stmt,int n) {
    const char *text=(const char *)sqlite3_column_text(stmt,n);
    return text ? [NSString stringWithUTF8String:text] ?: @"" : @"";
}

static void bindText(sqlite3_stmt *s,int i,NSString *v) {
    sqlite3_bind_text(s,i,v.UTF8String,-1,SQLITE_TRANSIENT);
}

static NSString *keyName(int key,int maj) {
    return key>0 ? [NSString stringWithFormat:@"%d%@",key,maj?@"B":@"A"] : @"";
}

static BOOL writeEvent(const LibraryEvent *e) {
    if (e->started) {
        sqlite3_stmt *s=prepare("INSERT INTO plays(session,played,deck,title,artist,genre,path,bpm,key) VALUES(?,?,?,?,?,?,?,?,?)");
        if (!s) return NO;
        bindText(s,1,currentSet);
        double age=(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-e->started)/1e9;
        sqlite3_bind_int64(s,2,(int64_t)(NSDate.date.timeIntervalSince1970-age-1));
        sqlite3_bind_int(s,3,e->deck+1);
        sqlite3_bind_text(s,4,e->track.title,-1,SQLITE_STATIC);
        sqlite3_bind_text(s,5,e->track.artist,-1,SQLITE_STATIC);
        sqlite3_bind_text(s,6,e->track.genre,-1,SQLITE_STATIC);
        sqlite3_bind_text(s,7,e->track.path,-1,SQLITE_STATIC);
        sqlite3_bind_double(s,8,e->track.bpm);
        bindText(s,9,keyName(e->track.key,e->track.major));
        BOOL success=sqlite3_step(s)==SQLITE_DONE;
        sqlite3_finalize(s);
        return success;
    }
    sqlite3_stmt *s=prepare("INSERT OR REPLACE INTO markers(audio,item,a,b) VALUES(?,?,?,?)");
    if (!s) return NO;
    BOOL ok=sqlite3_exec(store,"BEGIN IMMEDIATE",NULL,NULL,NULL)==SQLITE_OK;
    for (int i=0;i<LIB_ITEMS && ok;i++) {
        if (!(e->changes.valid&(1u<<i))) continue;
        sqlite3_reset(s);
        sqlite3_bind_text(s,1,e->id,-1,SQLITE_STATIC);
        sqlite3_bind_int(s,2,i);
        sqlite3_bind_double(s,3,e->changes.item[i].a);
        sqlite3_bind_double(s,4,e->changes.item[i].b);
        ok=sqlite3_step(s)==SQLITE_DONE;
    }
    sqlite3_finalize(s);
    if (ok) ok=sqlite3_exec(store,"COMMIT",NULL,NULL,NULL)==SQLITE_OK;
    if (!ok) sqlite3_exec(store,"ROLLBACK",NULL,NULL,NULL);
    return ok;
}

static void flushChanges(void) {
    LibraryEvent event;
    while (store && dj_library_next(&event)) {
        if (!writeEvent(&event)) {
            atomic_store(&writeFailed,true);
            return;
        }
        dj_library_ack();
        if (event.started || (event.changes.valid&(1u<<LIB_GRID))) atomic_fetch_add(&revision,1);
        atomic_store(&writeFailed,false);
    }
}

#import "cue_sync.h"

void dj_library_open(void) {
    dispatch_sync(libraryQueue(),^{
        if (store) return;
        NSString *home=getenv("HOME") ? @(getenv("HOME")) : NSHomeDirectory();
        NSString *root=[home stringByAppendingPathComponent:@"Library/Application Support/Sanguine"];
        [NSFileManager.defaultManager createDirectoryAtPath:root withIntermediateDirectories:YES attributes:nil error:nil];
        NSString *file=[root stringByAppendingPathComponent:@"Library.sqlite3"];
        const char *schema=
            "PRAGMA journal_mode=WAL;"
            "CREATE TABLE IF NOT EXISTS markers(audio TEXT,item INTEGER,a REAL,b REAL,PRIMARY KEY(audio,item));"
            "CREATE TABLE IF NOT EXISTS analysis_v2(path TEXT PRIMARY KEY,audio TEXT,bytes INTEGER,mtime INTEGER,"
            " bpm REAL,beat REAL,duration REAL,camelot INTEGER,major INTEGER);"
            "CREATE TABLE IF NOT EXISTS media(path TEXT PRIMARY KEY,audio TEXT,bpm REAL,key TEXT);"
            "CREATE TABLE IF NOT EXISTS plays(id INTEGER PRIMARY KEY,session TEXT,played INTEGER,deck INTEGER,"
            " title TEXT,artist TEXT,genre TEXT,path TEXT,bpm REAL,key TEXT);"
            "CREATE INDEX IF NOT EXISTS bysession ON plays(session,id);"
            "CREATE TABLE IF NOT EXISTS crates(id INTEGER PRIMARY KEY,name TEXT UNIQUE COLLATE NOCASE,rules BLOB);";
        if (sqlite3_open(file.fileSystemRepresentation,&store)!=SQLITE_OK ||
            sqlite3_exec(store,schema,NULL,NULL,NULL)!=SQLITE_OK) {
            sqlite3_close(store);
            store=NULL;
            atomic_store(&writeFailed,true);
            return;
        }
        sqlite3_busy_timeout(store,500);
        atomic_store(&writeFailed,false);
        currentSet=NSUUID.UUID.UUIDString;
        flushTimer=dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER,0,0,libraryQueue());
        dispatch_source_set_timer(flushTimer,DISPATCH_TIME_NOW,150*NSEC_PER_MSEC,30*NSEC_PER_MSEC);
        dispatch_source_set_event_handler(flushTimer,^{ @autoreleasepool { flushChanges(); } });
        dispatch_resume(flushTimer);
        cueStart();
    });
}

void dj_library_close(void) {
    dispatch_sync(libraryQueue(),^{
        cueStop();
        if (flushTimer) { dispatch_source_cancel(flushTimer); flushTimer=nil; }
        flushChanges();
        sqlite3_close(store);
        store=NULL;
    });
}

void dj_library_lookup(const char *idString,const char *path,float bpm,int key,int major,LibraryRecall *recall) {
    @autoreleasepool {
        dispatch_sync(libraryQueue(),^{
            flushChanges();
            sqlite3_stmt *s=prepare("SELECT item,a,b FROM markers WHERE audio=?");
            if (!s) return;
            sqlite3_bind_text(s,1,idString,-1,SQLITE_STATIC);
            while (sqlite3_step(s)==SQLITE_ROW) {
                int i=sqlite3_column_int(s,0);
                if (i>=0 && i<LIB_ITEMS) {
                    recall->item[i]=(LibraryPair){sqlite3_column_double(s,1),sqlite3_column_double(s,2)};
                    recall->valid|=1u<<i;
                }
            }
            sqlite3_finalize(s);
            s=prepare("INSERT OR REPLACE INTO media(path,audio,bpm,key) VALUES(?,?,?,?)");
            if (!s) return;
            sqlite3_bind_text(s,1,path,-1,SQLITE_STATIC);
            sqlite3_bind_text(s,2,idString,-1,SQLITE_STATIC);
            sqlite3_bind_double(s,3,bpm);
            bindText(s,4,keyName(key,major));
            if (sqlite3_step(s)==SQLITE_DONE) atomic_fetch_add(&revision,1);
            sqlite3_finalize(s);
        });
    }
}

#import "tempo_editor.h"

static NSString *startSet(void) {
    dj_library_reset_plays();
    __block NSString *session=nil;
    dispatch_sync(libraryQueue(),^{
        flushChanges();
        if (!store || atomic_load(&writeFailed)) return;
        currentSet=NSUUID.UUID.UUIDString;
        session=currentSet;
        atomic_fetch_add(&revision,1);
    });
    return session;
}

static NSArray *savedCrates(void) {
    NSMutableArray *result=[NSMutableArray new];
    sqlite3_stmt *s=prepare("SELECT id,name,rules FROM crates ORDER BY name COLLATE NOCASE");
    if (!s) return result;
    while (sqlite3_step(s)==SQLITE_ROW) {
        NSData *json=[NSData dataWithBytes:sqlite3_column_blob(s,2) length:sqlite3_column_bytes(s,2)];
        id rules=[NSJSONSerialization JSONObjectWithData:json options:0 error:nil];
        if ([rules isKindOfClass:NSDictionary.class])
            [result addObject:@{@"id":@(sqlite3_column_int64(s,0)),@"name":column(s,1),@"rules":rules}];
    }
    sqlite3_finalize(s);
    return result;
}

static int64_t saveCrate(int64_t existing,NSString *name,NSDictionary *rules) {
    NSData *json=[NSJSONSerialization dataWithJSONObject:rules options:0 error:nil];
    if (!json || !name.length) return 0;
    sqlite3_stmt *s=prepare(existing ? "UPDATE crates SET name=?,rules=? WHERE id=?" :
                                      "INSERT INTO crates(name,rules) VALUES(?,?)");
    if (!s) return 0;
    bindText(s,1,name);
    sqlite3_bind_blob(s,2,json.bytes,(int)json.length,SQLITE_TRANSIENT);
    if (existing) sqlite3_bind_int64(s,3,existing);
    BOOL ok=sqlite3_step(s)==SQLITE_DONE && sqlite3_changes(store)==1;
    sqlite3_finalize(s);
    return ok ? (existing ?: sqlite3_last_insert_rowid(store)) : 0;
}

static BOOL removeCrate(int64_t ident) {
    sqlite3_stmt *s=prepare("DELETE FROM crates WHERE id=?");
    if (!s) return NO;
    sqlite3_bind_int64(s,1,ident);
    BOOL ok=sqlite3_step(s)==SQLITE_DONE && sqlite3_changes(store)==1;
    sqlite3_finalize(s);
    return ok;
}

static NSArray *sessions(void) {
    NSMutableArray *result=[NSMutableArray new];
    sqlite3_stmt *s=prepare("SELECT session,MIN(played),COUNT(*) FROM plays GROUP BY session ORDER BY MAX(id) DESC");
    if (!s) return result;
    while (sqlite3_step(s)==SQLITE_ROW) {
        NSString *ident=column(s,0);
        if ([ident isEqual:currentSet]) continue;
        NSDate *date=[NSDate dateWithTimeIntervalSince1970:sqlite3_column_int64(s,1)];
        NSString *title=[NSDateFormatter localizedStringFromDate:date dateStyle:NSDateFormatterMediumStyle timeStyle:NSDateFormatterMediumStyle];
        [result addObject:@{@"id":ident,@"name":[NSString stringWithFormat:@"%@ · %d",title,sqlite3_column_int(s,2)]}];
    }
    sqlite3_finalize(s);
    return result;
}

static NSArray *history(NSString *session) {
    sqlite3_stmt *s=prepare("SELECT id,played,title,artist,genre,path,bpm,key,deck,session FROM plays WHERE ?='' OR session=? ORDER BY id");
    NSMutableArray *rows=[NSMutableArray new];
    if (!s) return rows;
    bindText(s,1,session);
    bindText(s,2,session);
    NSDateFormatter *fmt=[NSDateFormatter new];
    fmt.locale=[NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    fmt.dateFormat=@"yyyy-MM-dd HH:mm:ss";
    while (sqlite3_step(s)==SQLITE_ROW) {
        NSString *date=[fmt stringFromDate:[NSDate dateWithTimeIntervalSince1970:sqlite3_column_int64(s,1)]];
        [rows addObject:@{@"id":@(sqlite3_column_int64(s,0)),@"time":date,@"title":column(s,2),@"artist":column(s,3),
            @"genre":column(s,4),@"path":column(s,5),@"bpm":@(sqlite3_column_double(s,6)),@"key":column(s,7),
            @"deck":@(sqlite3_column_int(s,8)),@"session":column(s,9)}];
    }
    sqlite3_finalize(s);
    return rows;
}

static NSArray *localTracks(void) {
    NSMutableDictionary *analysis=[NSMutableDictionary new];
    sqlite3_stmt *s=prepare("SELECT path,COALESCE(markers.a,media.bpm),media.key FROM media LEFT JOIN markers "
                            "ON media.audio=markers.audio AND markers.item=?");
    if (s) {
        sqlite3_bind_int(s,1,LIB_GRID);
        while (sqlite3_step(s)==SQLITE_ROW) analysis[column(s,0)]=@[@(sqlite3_column_double(s,1)),column(s,2)];
        sqlite3_finalize(s);
    }
    LibraryTrack *tracks=calloc(4096,sizeof *tracks);
    if (!tracks) return @[];
    int n=dj_library_snapshot(tracks,4096);
    NSMutableArray *rows=[NSMutableArray arrayWithCapacity:n];
    for (int i=0;i<n;i++) {
        const LibraryTrack *t=&tracks[i];
        NSString *path=@(t->path) ?: @"";
        NSArray *a=analysis[path];
        [rows addObject:@{@"id":path,@"path":path,@"title":@(t->title) ?: @"",@"artist":@(t->artist) ?: @"",
            @"genre":@(t->genre) ?: @"", @"bpm":a ? a[0] : @(t->bpm),@"key":a ? a[1] : keyName(t->key,t->major),
            @"source":t->source ? @"Local" : @"SoFTTSeek"}];
    }
    free(tracks);
    [rows sortUsingComparator:^NSComparisonResult(NSDictionary *a,NSDictionary *b){
        return [a[@"title"] localizedStandardCompare:b[@"title"]];
    }];
    return rows;
}

static BOOL matchesTrack(NSDictionary *row,NSDictionary *rules,NSString *search) {
    if (search.length) {
        BOOL match=NO;
        for (NSString *field in @[@"title",@"artist",@"genre",@"key",@"time",@"path"]) {
            if ([row[field] localizedCaseInsensitiveContainsString:search]) { match=YES; break; }
        }
        if (!match && ![sgDisplayKey(row[@"key"]) localizedCaseInsensitiveContainsString:search]) return NO;
    }
    if (!rules.count) return YES;
    double bpm=[row[@"bpm"] doubleValue];
    BOOL any=[rules[@"any"] boolValue];
    int passed=0,asked=0;
    for (NSString *field in @[@"title",@"artist",@"genre",@"key",@"source"]) {
        NSString *value=rules[field];
        if (!value.length) continue;
        asked++;
        if ([field isEqual:@"key"] || [field isEqual:@"source"]) {
            if ([row[field] caseInsensitiveCompare:value]==NSOrderedSame) passed++;
        } else if ([row[field] localizedCaseInsensitiveContainsString:value]) passed++;
    }
    if ([rules[@"min"] length] || [rules[@"max"] length]) {
        asked++;
        if (bpm>0 && bpm>=[rules[@"min"] doubleValue] && (![rules[@"max"] length] || bpm<=[rules[@"max"] doubleValue])) passed++;
    }
    return !asked || (any ? passed>0 : passed==asked);
}

// Quote every cell, escape embedded double quotes, and force spreadsheet
// expressions in user-supplied tags to be treated as literal text.
static NSString *csv(NSArray *rows) {
    NSArray *fields=@[@"time",@"deck",@"artist",@"title",@"genre",@"bpm",@"key",@"source",@"session"];
    NSMutableString *out=[NSMutableString stringWithString:@"Time,Deck,Artist,Title,Genre,BPM,Key,Source,Set ID\r\n"];
    for (NSDictionary *row in rows) {
        NSMutableArray *cells=[NSMutableArray new];
        for (NSString *field in fields) {
            NSString *v=[row[field] description] ?: @"";
            NSString *trim=[v stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
            if (trim.length && [@"=+-@" containsString:[trim substringToIndex:1]]) v=[@"'" stringByAppendingString:v];
            [cells addObject:[NSString stringWithFormat:@"\"%@\"",[v stringByReplacingOccurrencesOfString:@"\"" withString:@"\"\""]]];
        }
        [out appendFormat:@"%@\r\n",[cells componentsJoinedByString:@","]];
    }
    return out;
}

@interface LibrarySurface : NSView
@end
@implementation LibrarySurface
- (BOOL)isFlipped { return YES; }
@end

@interface SanguineLibrary : NSObject <NSWindowDelegate,NSTableViewDataSource,NSTableViewDelegate,NSTextFieldDelegate,NSSearchFieldDelegate> {
    NSPanel *panel;
    NSSegmentedControl *tabs;
    NSSearchField *search;
    NSPopUpButton *chooser;
    NSButton *create,*edit,*remove,*exportButton;
    NSTableView *table;
    NSTextField *status,*hint,*count;
    NSArray *rows,*allRows,*options;
    NSDictionary *crate;
    NSString *setID;
    uint64_t observed,libraryGeneration;
    NSUInteger request;
    NSTimer *timer;
    NSPanel *editor;
    NSDictionary *ruleFields;
    NSPopUpButton *match,*source,*key;
    NSTextField *crateName,*feedback;
    int64_t editingID;
}
- (void)show;
@end

static SanguineLibrary *libraryWindow;
void dj_show_library(void) {
    if (!libraryWindow) libraryWindow=[SanguineLibrary new];
    [libraryWindow show];
}

@implementation SanguineLibrary
- (NSTextField *)label:(NSString *)text in:(NSView *)view frame:(NSRect)frame size:(CGFloat)size {
    NSTextField *label=[NSTextField labelWithString:text];
    label.frame=frame;
    label.font=[NSFont systemFontOfSize:size weight:size>14 ? NSFontWeightSemibold : NSFontWeightRegular];
    if (size<13) label.textColor=NSColor.secondaryLabelColor;
    label.lineBreakMode=NSLineBreakByTruncatingTail;
    [view addSubview:label];
    return label;
}

- (NSButton *)button:(NSString *)text in:(NSView *)view frame:(NSRect)frame action:(SEL)action {
    NSButton *btn=[NSButton buttonWithTitle:text target:self action:action];
    btn.frame=frame;
    [view addSubview:btn];
    return btn;
}

- (NSPopUpButton *)popup:(NSView *)view frame:(NSRect)frame action:(SEL)action {
    NSPopUpButton *popup=[[NSPopUpButton alloc] initWithFrame:frame pullsDown:NO];
    popup.target=self; popup.action=action;
    [view addSubview:popup];
    return popup;
}

- (void)build {
    NSRect frame=NSMakeRect(0,0,866,550);
    panel=[[NSPanel alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable
        backing:NSBackingStoreBuffered defer:NO];
    panel.contentView=[[LibrarySurface alloc] initWithFrame:frame];
    panel.title=@"Sanguine Library";
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(keyFormatChanged:) name:SGKeyFormatChanged object:nil];
    panel.releasedWhenClosed=NO;
    panel.delegate=self;
    [panel center];
    NSView *v=panel.contentView;
    tabs=[NSSegmentedControl segmentedControlWithLabels:@[@"Smart Crates",@"Set History"]
        trackingMode:NSSegmentSwitchTrackingSelectOne target:self action:@selector(switchPage:)];
    tabs.frame=NSMakeRect(17,14,282,32);
    tabs.selectedSegment=0;
    [v addSubview:tabs];
    search=[[NSSearchField alloc] initWithFrame:NSMakeRect(561,17,284,26)];
    search.delegate=self;
    [v addSubview:search];
    chooser=[self popup:v frame:NSMakeRect(15,58,281,30) action:@selector(pick:)];
    create=[self button:@"New Crate" in:v frame:NSMakeRect(303,58,101,30) action:@selector(create:)];
    edit=[self button:@"Edit Rules" in:v frame:NSMakeRect(410,58,99,30) action:@selector(edit:)];
    remove=[self button:@"Delete" in:v frame:NSMakeRect(515,58,85,30) action:@selector(remove:)];
    exportButton=[self button:@"Export CSV…" in:v frame:NSMakeRect(719,58,133,30) action:@selector(export:)];
    hint=[self label:@"" in:v frame:NSMakeRect(21,96,820,22) size:12];
    NSScrollView *scroll=[[NSScrollView alloc] initWithFrame:NSMakeRect(19,124,828,334)];
    scroll.hasVerticalScroller=YES;
    scroll.autohidesScrollers=YES;
    scroll.borderType=NSBezelBorder;
    table=[[NSTableView alloc] initWithFrame:scroll.bounds];
    table.style=NSTableViewStylePlain;
    table.delegate=self;
    table.dataSource=self;
    table.rowHeight=26;
    table.usesAlternatingRowBackgroundColors=YES;
    table.columnAutoresizingStyle=NSTableViewLastColumnOnlyAutoresizingStyle;
    table.allowsColumnReordering=NO;
    NSArray *ids=@[@"time",@"deck",@"title",@"artist",@"genre",@"bpm",@"key",@"source"];
    NSArray *names=@[@"Played",@"Deck",@"Title",@"Artist",@"Genre",@"BPM",@"Key",@"Source"];
    for (NSUInteger i=0;i<ids.count;i++) {
        NSTableColumn *c=[[NSTableColumn alloc] initWithIdentifier:ids[i]];
        c.title=names[i];
        c.minWidth=38;
        [table addTableColumn:c];
    }
    scroll.documentView=table;
    [v addSubview:scroll];
    count=[self label:@"" in:v frame:NSMakeRect(21,472,115,22) size:13];
    status=[self label:@"" in:v frame:NSMakeRect(21,502,450,26) size:12];
    [self label:@"Load selected track" in:v frame:NSMakeRect(480,472,362,22) size:12];
    for (int i=0;i<4;i++) {
        NSString *name=[NSString stringWithFormat:@"Deck %d",i+1];
        NSButton *b=[self button:name in:v frame:NSMakeRect(475+96*i,494,89,34) action:@selector(load:)];
        b.tag=i;
    }
}

- (void)show {
    if (!panel) [self build];
    if (!timer) timer=[NSTimer scheduledTimerWithTimeInterval:.6 target:self selector:@selector(tick:) userInfo:nil repeats:YES];
    [self switchPage:nil];
    [panel makeKeyAndOrderFront:nil];
}

- (void)windowWillClose:(NSNotification *)note {
    if (note.object==panel) {
        [timer invalidate]; timer=nil;
        ++request;
        [NSApp.mainWindow makeKeyWindow];
    }
}

- (void)keyFormatChanged:(NSNotification *)note {
    if (panel.visible) [self applyFilter];
}

- (void)switchPage:(id)sender {
    BOOL sets=tabs.selectedSegment==1;
    create.title=sets ? @"New Set" : @"New Crate";
    edit.hidden=remove.hidden=sets;
    search.placeholderString=sets ? @"Search tracks or date" : @"Search within crate";
    if (sender) search.stringValue=@"";
    NSInteger widths[]={143,43,sets ? 173 : 245,sets ? 130 : 160,sets ? 84 : 110,56,60,96};
    for (int i=0;i<8;i++) {
        NSTableColumn *c=table.tableColumns[i];
        c.hidden=i<=1 ? !sets : i==7 && sets;
        c.width=widths[i];
    }
    status.stringValue=@"";
    allRows=@[];
    [self applyFilter];
    [self refresh];
}

- (void)tick:(id)sender {
    if (atomic_load(&writeFailed)) status.stringValue=@"Saving failed. Check free space and file permissions.";
    else if ([status.stringValue hasPrefix:@"Saving failed."]) status.stringValue=@"";
    if (observed!=atomic_load(&revision) || (tabs.selectedSegment==0 && libraryGeneration!=dj_lib_gen()))
        [self refresh];
}

- (void)refresh {
    BOOL sets=tabs.selectedSegment==1;
    NSUInteger token=++request;
    observed=atomic_load(&revision);
    libraryGeneration=dj_lib_gen();
    NSString *selectedSet=setID;
    NSNumber *selectedCrate=crate[@"id"];
    dispatch_async(libraryQueue(),^{
        @autoreleasepool {
            flushChanges();
            NSArray *items=sets ? sessions() : savedCrates();
            NSString *target=selectedSet ?: currentSet;
            NSArray *tracks=sets ? history(target) : localTracks();
            dispatch_async(dispatch_get_main_queue(),^{
                if (token!=self->request) return;
                self->options=items;
                [self->chooser removeAllItems];
                if (sets) {
                    [self->chooser addItemsWithTitles:@[@"Current set",@"All sets"]];
                    self->setID=selectedSet;
                } else {
                    [self->chooser addItemWithTitle:@"All library tracks"];
                    self->crate=nil;
                }
                NSInteger selection=sets && [selectedSet isEqual:@""] ? 1 : 0;
                for (NSDictionary *item in items) {
                    // Two sets can start in the same second and share a title.
                    [self->chooser.menu addItemWithTitle:item[@"name"] action:nil keyEquivalent:@""];
                    if (sets ? [item[@"id"] isEqual:selectedSet] : [item[@"id"] isEqual:selectedCrate]) {
                        selection=self->chooser.numberOfItems-1;
                        if (!sets) self->crate=item;
                    }
                }
                [self->chooser selectItemAtIndex:selection];
                self->allRows=tracks;
                [self applyFilter];
            });
        }
    });
}

- (void)pick:(id)sender {
    NSInteger i=chooser.indexOfSelectedItem;
    status.stringValue=@"";
    if (tabs.selectedSegment==1) {
        setID=i==0 ? nil : i==1 ? @"" : options[i-2][@"id"];
        allRows=@[];
        [self applyFilter];
        [self refresh];
    } else {
        crate=i>0 ? options[i-1] : nil;
        [self applyFilter];
    }
}

- (void)applyFilter {
    BOOL sets=tabs.selectedSegment==1;
    edit.enabled=remove.enabled=!!crate;
    NSDictionary *rules=sets ? nil : crate[@"rules"];
    if (sets) hint.stringValue=@"One entry per deck load after a second on the master. Headphone previews are excluded.";
    else if (!crate) hint.stringValue=@"Create a crate to group tracks automatically by tags, tempo, musical key or source.";
    else {
        NSMutableArray *terms=[NSMutableArray new];
        for (NSString *field in @[@"title",@"artist",@"genre",@"key",@"source",@"min",@"max"])
            if ([rules[field] length]) [terms addObject:[NSString stringWithFormat:@"%@ %@",field,[field isEqual:@"key"]?sgDisplayKey(rules[field]):rules[field]]];
        hint.stringValue=[NSString stringWithFormat:@"Match %@   ·   %@",[rules[@"any"] boolValue]?@"any":@"all",
                          [terms componentsJoinedByString:@"   ·   "]];
    }
    hint.toolTip=hint.stringValue;
    NSInteger old=table.selectedRow;
    id selection=old>=0 && (NSUInteger)old<rows.count ? rows[old][@"id"] : nil;
    NSMutableArray *filtered=[NSMutableArray new];
    NSInteger next=-1;
    for (NSDictionary *row in allRows) if (matchesTrack(row,rules,search.stringValue)) {
        if ([row[@"id"] isEqual:selection]) next=filtered.count;
        [filtered addObject:row];
    }
    rows=filtered;
    [table reloadData];
    if (next>=0) [table selectRowIndexes:[NSIndexSet indexSetWithIndex:next] byExtendingSelection:NO];
    else [table deselectAll:nil];
    count.stringValue=[NSString stringWithFormat:@"%lu %@",rows.count,rows.count==1?@"track":@"tracks"];
    exportButton.enabled=rows.count>0;
    if (atomic_load(&writeFailed)) status.stringValue=@"Saving failed. Check free space and file permissions.";
    else if (!rows.count || [status.stringValue hasPrefix:@"No "])
        status.stringValue=rows.count ? @"" : sets ? @"No plays match this set and search." : @"No tracks match these filters.";
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)sender { return rows.count; }
- (NSView *)tableView:(NSTableView *)sender viewForTableColumn:(NSTableColumn *)column row:(NSInteger)i {
    NSTextField *cell=[sender makeViewWithIdentifier:column.identifier owner:self];
    if (!cell) {
        cell=[NSTextField labelWithString:@""];
        cell.identifier=column.identifier;
        cell.lineBreakMode=NSLineBreakByTruncatingTail;
        cell.font=[NSFont systemFontOfSize:12];
    }
    id value=rows[i][column.identifier];
    if ([column.identifier isEqual:@"bpm"])
        cell.stringValue=[value doubleValue]>0 ? [NSString stringWithFormat:@"%.1f",[value doubleValue]] : @"—";
    else if ([column.identifier isEqual:@"key"]) cell.stringValue=sgDisplayKey(value);
    else cell.stringValue=[value description] ?: @"";
    cell.toolTip=[cell.stringValue isEqual:@"—"] ? @"Load the track to analyze it." : cell.stringValue;
    return cell;
}

- (void)load:(NSButton *)button {
    NSInteger selected=table.selectedRow;
    if (selected<0 || (NSUInteger)selected>=rows.count) { status.stringValue=@"Select a track first."; return; }
    int deck=(int)button.tag;
    if (dj_deck_is_playing(deck) || dj_deck_is_loading(deck)) {
        status.stringValue=@"That deck is busy. Pause playback or wait for loading."; return;
    }
    NSDictionary *row=rows[selected];
    if (![NSFileManager.defaultManager isReadableFileAtPath:row[@"path"]]) {
        status.stringValue=@"The original audio file is unavailable."; return;
    }
    dj_deck_load_file(deck,[row[@"path"] fileSystemRepresentation],[row[@"title"] UTF8String],
                      [row[@"artist"] UTF8String],[row[@"genre"] UTF8String]);
    status.stringValue=[NSString stringWithFormat:@"Loading %@ on deck %d…",row[@"title"],deck+1];
}

- (void)export:(id)sender {
    NSArray *selection=rows;
    NSSavePanel *save=NSSavePanel.savePanel;
    save.nameFieldStringValue=tabs.selectedSegment==1 ? @"Sanguine Set.csv" : @"Sanguine Crate.csv";
    [save beginSheetModalForWindow:panel completionHandler:^(NSModalResponse response) {
        if (response!=NSModalResponseOK) return;
        NSError *error=nil;
        BOOL ok=[csv(selection) writeToURL:save.URL atomically:YES encoding:NSUTF8StringEncoding error:&error];
        self->status.stringValue=ok ? @"Exported visible tracks." : error.localizedDescription;
    }];
}

- (void)create:(id)sender {
    if (tabs.selectedSegment==1) {
        if (!startSet()) { status.stringValue=@"Couldn’t begin a new set."; return; }
        setID=nil;
        search.stringValue=@"";
        [self refresh];
    } else [self openEditor:nil];
}
- (void)edit:(id)sender { [self openEditor:crate]; }

- (void)remove:(id)sender {
    NSDictionary *selected=crate;
    NSAlert *alert=[NSAlert new];
    alert.messageText=[NSString stringWithFormat:@"Delete “%@”?",selected[@"name"]];
    alert.informativeText=@"This removes the crate. Your files and saved markers stay in the library.";
    [alert addButtonWithTitle:@"Delete Crate"];
    [alert addButtonWithTitle:@"Cancel"];
    [alert beginSheetModalForWindow:panel completionHandler:^(NSModalResponse response) {
        if (response!=NSAlertFirstButtonReturn) return;
        __block BOOL removed=NO;
        dispatch_sync(libraryQueue(),^{ removed=removeCrate([selected[@"id"] longLongValue]); });
        if (removed) { self->crate=nil; [self refresh]; }
        else self->status.stringValue=@"Couldn’t delete this crate.";
    }];
}

- (void)openEditor:(NSDictionary *)existing {
    NSRect rect=NSMakeRect(0,0,520,412);
    editor=[[NSPanel alloc] initWithContentRect:rect styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
    editor.releasedWhenClosed=NO;
    editor.contentView=[[LibrarySurface alloc] initWithFrame:rect];
    NSView *v=editor.contentView;
    editingID=[existing[@"id"] longLongValue];
    NSDictionary *rules=existing[@"rules"];
    [self label:existing ? @"Edit Smart Crate" : @"New Smart Crate" in:v frame:NSMakeRect(23,19,270,28) size:17];
    match=[self popup:v frame:NSMakeRect(305,14,195,32) action:@selector(previewRules:)];
    [match addItemsWithTitles:@[@"Match all rules",@"Match any rule"]];
    [match selectItemAtIndex:[rules[@"any"] boolValue]?1:0];
    NSMutableDictionary *fields=[NSMutableDictionary new];
    NSArray *labels=@[@"Crate name",@"Title contains",@"Artist contains",@"Genre contains",@"BPM from",@"to"];
    NSArray *ids=@[@"name",@"title",@"artist",@"genre",@"min",@"max"];
    for (int i=0;i<6;i++) {
        int y=58+MIN(i,4)*39;
        [self label:labels[i] in:v frame:NSMakeRect(i==5?311:24,y+3,122,23) size:13];
        NSTextField *field=[[NSTextField alloc] initWithFrame:NSMakeRect(i==5?343:153,y,i>=4?153:343,25)];
        field.stringValue=(i ? rules[ids[i]] : existing[@"name"]) ?: @"";
        field.placeholderString=i==0?@"e.g. Late night":i==4?@"Minimum":i==5?@"Maximum":@"Any";
        field.delegate=self;
        fields[ids[i]]=field;
        [v addSubview:field];
    }
    ruleFields=fields;
    crateName=fields[@"name"];
    [self label:@"Key" in:v frame:NSMakeRect(24,257,120,22) size:13];
    key=[self popup:v frame:NSMakeRect(149,250,149,31) action:@selector(previewRules:)];
    [key addItemWithTitle:@"Any key"];
    for (int n=1;n<=12;n++) {
        for (int major=0;major<=1;major++) {
            NSString *code=keyName(n,major);
            [key addItemWithTitle:sgDisplayKey(code)];
            key.lastItem.representedObject=code;
            if ([rules[@"key"] isEqual:code]) [key selectItem:key.lastItem];
        }
    }
    source=[self popup:v frame:NSMakeRect(304,250,196,31) action:@selector(previewRules:)];
    [source addItemsWithTitles:@[@"Any source",@"Local",@"SoFTTSeek"]];
    if ([rules[@"source"] length]) [source selectItemWithTitle:rules[@"source"]];
    feedback=[self label:@"" in:v frame:NSMakeRect(24,304,470,23) size:13];
    [self button:@"Cancel" in:v frame:NSMakeRect(261,351,106,35) action:@selector(cancel:)].keyEquivalent=@"\e";
    [self button:@"Save Crate" in:v frame:NSMakeRect(372,351,128,35) action:@selector(save:)].keyEquivalent=@"\r";
    [self previewRules:nil];
    [panel beginSheet:editor completionHandler:nil];
    [editor makeFirstResponder:crateName];
}

- (NSDictionary *)rules {
    NSMutableDictionary *r=[NSMutableDictionary dictionaryWithDictionary:@{@"any":@(match.indexOfSelectedItem==1)}];
    for (NSString *field in @[@"title",@"artist",@"genre",@"min",@"max"]) {
        NSString *value=[[ruleFields[field] stringValue] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        if (!value.length) continue;
        if ([field isEqual:@"min"] || [field isEqual:@"max"]) {
            NSScanner *scan=[NSScanner scannerWithString:[value stringByReplacingOccurrencesOfString:@"," withString:@"."]];
            double bpm=0;
            if (![scan scanDouble:&bpm] || !scan.isAtEnd || !isfinite(bpm) || bpm<=0 || bpm>999) {
                feedback.stringValue=@"Enter a BPM between 0 and 999.";
                return nil;
            }
            value=[@(bpm) stringValue];
        }
        r[field]=value;
    }
    if (r[@"min"] && r[@"max"] && [r[@"min"] doubleValue]>[r[@"max"] doubleValue]) {
        feedback.stringValue=@"The minimum BPM exceeds the maximum.";
        return nil;
    }
    if (source.indexOfSelectedItem>0) r[@"source"]=source.titleOfSelectedItem;
    if (key.indexOfSelectedItem>0) r[@"key"]=key.selectedItem.representedObject;
    if (r.count==1) {
        feedback.stringValue=@"Add a rule to see matching tracks.";
        return nil;
    }
    return r;
}

- (void)controlTextDidChange:(NSNotification *)note {
    if (note.object==search) { status.stringValue=@""; [self applyFilter]; }
    else if (editor) [self previewRules:nil];
}
- (void)previewRules:(id)sender {
    NSDictionary *rules=[self rules];
    if (!rules) return;
    NSInteger matches=0;
    for (NSDictionary *row in allRows) if (matchesTrack(row,rules,@"")) matches++;
    feedback.stringValue=[NSString stringWithFormat:@"%ld matching %@ · Updates with your library",matches,matches==1?@"track":@"tracks"];
}

- (void)cancel:(id)sender {
    [panel endSheet:editor];
    editor=nil;
}

- (void)save:(id)sender {
    NSString *name=[crateName.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (!name.length) { feedback.stringValue=@"Name this crate."; return; }
    NSDictionary *rules=[self rules];
    if (!rules) return;
    __block int64_t ident=0;
    dispatch_sync(libraryQueue(),^{ ident=saveCrate(self->editingID,name,rules); });
    if (!ident) { feedback.stringValue=@"Couldn’t save. Check the name and available disk space."; return; }
    [self cancel:nil];
    crate=@{@"id":@(ident)};
    search.stringValue=@"";
    [self refresh];
}
@end

// Dual Browse shares localTracks and the serialized library queue.
#import "browse_panel.h"
