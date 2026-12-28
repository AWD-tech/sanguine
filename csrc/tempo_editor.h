// Included by library.m to share the serialized SQLite store and its marker
// transaction. Neither audio rendering nor UI painting decodes any tracks.
#import <sys/stat.h>
#import "tempo_api.h"

static sqlite3_int64 fileTime(struct stat st) {
    return st.st_mtimespec.tv_sec*1000000000LL+st.st_mtimespec.tv_nsec;
}

// The original measurement is always separate from a manual grid. The grid
// is keyed by the audio fingerprint, so it survives rescans and file moves.
static bool readMeasurement(NSString *path,struct stat st,TempoInfo *t) {
    sqlite3_stmt *s=prepare("SELECT audio,bpm,beat,duration,camelot,major FROM analysis_v1 "
                            "WHERE path=? AND bytes=? AND mtime=?");
    if (!s) return false;
    bindText(s,1,path);
    sqlite3_bind_int64(s,2,st.st_size);
    sqlite3_bind_int64(s,3,fileTime(st));
    bool found=sqlite3_step(s)==SQLITE_ROW;
    if (found) {
        strlcpy(t->path,path.fileSystemRepresentation,sizeof t->path);
        strlcpy(t->fingerprint,column(s,0).UTF8String,sizeof t->fingerprint);
        t->bpm=sqlite3_column_double(s,1); t->offset=sqlite3_column_double(s,2);
        t->duration=sqlite3_column_double(s,3); t->key=sqlite3_column_int(s,4);
        t->major=sqlite3_column_int(s,5);
    }
    sqlite3_finalize(s);
    return found;
}

static void writeMeasurement(NSString *path,struct stat st,TempoInfo t) {
    sqlite3_stmt *s=prepare("INSERT OR REPLACE INTO analysis_v1 VALUES(?,?,?,?,?,?,?,?,?)");
    if (!s) return;
    bindText(s,1,path);
    sqlite3_bind_text(s,2,t.fingerprint,-1,SQLITE_STATIC);
    sqlite3_bind_int64(s,3,st.st_size);
    sqlite3_bind_int64(s,4,fileTime(st));
    sqlite3_bind_double(s,5,t.bpm); sqlite3_bind_double(s,6,t.offset);
    sqlite3_bind_double(s,7,t.duration);
    sqlite3_bind_int(s,8,t.key); sqlite3_bind_int(s,9,t.major);
    sqlite3_step(s);
    sqlite3_finalize(s);
}

static TempoInfo withCorrections(TempoInfo t) {
    flushChanges();
    sqlite3_stmt *s=prepare("SELECT a,b FROM markers WHERE audio=? AND item=?");
    if (!s) return t;
    sqlite3_bind_text(s,1,t.fingerprint,-1,SQLITE_STATIC);
    sqlite3_bind_int(s,2,LIB_GRID);
    if (sqlite3_step(s)==SQLITE_ROW) {
        double bpm=sqlite3_column_double(s,0),offset=sqlite3_column_double(s,1);
        if (bpm>20 && bpm<=400 && offset>=0 && offset<t.duration) {
            t.bpm=bpm; t.offset=offset; t.locked=true;
        }
    }
    sqlite3_finalize(s);
    return t;
}

static bool measurePath(NSString *path,bool force,TempoInfo *raw,TempoInfo *effective) {
    struct stat st;
    const char *file=path.fileSystemRepresentation;
    if (!file || file[0]!='/' || strlen(file)>=DJ_STR_PATH ||
        stat(file,&st) || !S_ISREG(st.st_mode)) return false;
    __block bool cached=false;
    if (!force) dispatch_sync(libraryQueue(),^{cached=readMeasurement(path,st,raw);});
    if (!cached) {
        if (!dj_analyze_local(file,raw)) return false;
        struct stat after;
        if (stat(file,&after) || fileTime(st)!=fileTime(after) || st.st_size!=after.st_size) return false;
    }
    dispatch_sync(libraryQueue(),^{
        if (!cached) writeMeasurement(path,st,*raw);
        *effective=withCorrections(*raw);
        dj_apply_analysis(effective,false);
    });
    return true;
}

static bool saveCorrection(TempoInfo t) {
    if (t.locked && (!isfinite(t.bpm) || t.bpm<41 || t.bpm>400 ||
                     !isfinite(t.offset) || t.offset<0 || t.offset>=t.duration)) return false;
    __block bool ok=false;
    dispatch_sync(libraryQueue(),^{
        flushChanges();
        if (!store || atomic_load(&writeFailed)) return;
        if (t.locked) {
            LibraryEvent e={0};
            strlcpy(e.id,t.fingerprint,sizeof e.id);
            e.changes.valid=1u<<LIB_GRID;
            e.changes.item[LIB_GRID]=(LibraryPair){t.bpm,t.offset};
            ok=writeEvent(&e);
        } else {
            sqlite3_stmt *s=prepare("DELETE FROM markers WHERE audio=? AND item=?");
            if (!s) return;
            sqlite3_bind_text(s,1,t.fingerprint,-1,SQLITE_STATIC);
            sqlite3_bind_int(s,2,LIB_GRID);
            ok=sqlite3_step(s)==SQLITE_DONE;
            sqlite3_finalize(s);
        }
        if (ok) {
            atomic_fetch_add(&revision,1);
            dj_apply_analysis(&t,true);
        }
    });
    return ok;
}

// One utility worker bounds memory use on a large library. An explicit
// command can skip that backlog and succeeds without loading a performance deck.
static dispatch_queue_t analysisQueue(bool interactive) {
    static dispatch_queue_t background,requested;
    static dispatch_once_t once;
    dispatch_once(&once,^{
        background=dispatch_queue_create("dev.blood.sanguine.measure",
            dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL,QOS_CLASS_UTILITY,0));
        requested=dispatch_queue_create("dev.blood.sanguine.reanalyze",DISPATCH_QUEUE_SERIAL);
    });
    return interactive ? requested : background;
}

void dj_queue_analysis(const char *path) {
    if (!path || path[0]!='/') return;
    @autoreleasepool {
        NSString *file=@(path);
        dispatch_async(analysisQueue(false),^{@autoreleasepool {
            TempoInfo raw={0},effective={0};
            measurePath(file,false,&raw,&effective);
        }});
    }
}

@interface SanguineTempoPanel : NSPanel <NSWindowDelegate>
@property TempoInfo raw;
@property NSTextField *bpm,*offset,*status,*track;
@property NSButton *reset;
@property double firstTap,lastTap;
@property int taps;
@property bool ready;
@property NSInteger request;
@end

@implementation SanguineTempoPanel
- (NSTextField *)label:(NSString *)text frame:(NSRect)frame {
    NSTextField *label=[NSTextField labelWithString:text];
    label.frame=frame;
    label.lineBreakMode=NSLineBreakByTruncatingMiddle;
    [self.contentView addSubview:label];
    return label;
}
- (NSButton *)button:(NSString *)text action:(SEL)action x:(int)x y:(int)y width:(int)width {
    NSButton *b=[NSButton buttonWithTitle:text target:self action:action];
    b.frame=NSMakeRect(x,y,width,32);
    [self.contentView addSubview:b];
    return b;
}
- (NSTextField *)entry:(int)y {
    NSTextField *field=[NSTextField textFieldWithString:@""];
    field.frame=NSMakeRect(25,y,130,32);
    field.font=[NSFont monospacedDigitSystemFontOfSize:19 weight:NSFontWeightMedium];
    [self.contentView addSubview:field];
    return field;
}
- (instancetype)init {
    self=[super initWithContentRect:NSMakeRect(0,0,418,318)
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable
        backing:NSBackingStoreBuffered defer:NO];
    if (!self) return nil;
    self.title=@"Tempo & Beatgrid";
    self.releasedWhenClosed=NO;
    self.delegate=self;
    _track=[self label:@"" frame:NSMakeRect(25,276,367,23)];
    _track.font=[NSFont systemFontOfSize:15 weight:NSFontWeightSemibold];
    [self label:@"Tempo (BPM)" frame:NSMakeRect(25,243,150,20)];
    _bpm=[self entry:205];
    [self button:@"½" action:@selector(halve:) x:163 y:205 width:49];
    [self button:@"×2" action:@selector(doubleTempo:) x:218 y:205 width:49];
    [self button:@"Tap • Space" action:@selector(tap:) x:273 y:205 width:124];
    [self label:@"Space to tap the beat   ·   ⌥↓ to halve   ·   ⌥↑ to double"
          frame:NSMakeRect(25,178,380,20)].textColor=NSColor.secondaryLabelColor;
    [self label:@"First downbeat (seconds)" frame:NSMakeRect(25,145,330,20)];
    _offset=[self entry:108];
    [self button:@"−10 ms" action:@selector(earlier:) x:163 y:108 width:94];
    [self button:@"+10 ms" action:@selector(later:) x:263 y:108 width:94];
    _status=[self label:@"" frame:NSMakeRect(25,72,375,23)];
    _reset=[self button:@"Use detected" action:@selector(resetGrid:) x:18 y:21 width:134];
    [self button:@"Cancel" action:@selector(cancelOperation:) x:170 y:21 width:88].keyEquivalent=@"\033";
    [self button:@"Save & Lock" action:@selector(save:) x:264 y:21 width:134].keyEquivalent=@"\r";
    [self center];
    return self;
}
- (void)showTrack:(NSString *)file {
    self.track.stringValue=file.lastPathComponent;
    self.taps=0;
    self.ready=false;
    self.bpm.stringValue=self.offset.stringValue=@"";
    self.status.stringValue=@"Reading beatgrid…";
    for (NSControl *c in self.contentView.subviews)
        if ([c isKindOfClass:NSControl.class] && c.action!=@selector(cancelOperation:)) c.enabled=NO;
    [self makeKeyAndOrderFront:nil];
}
- (void)populate:(TempoInfo)t original:(TempoInfo)raw {
    self.raw=raw;
    self.ready=true;
    for (NSControl *c in self.contentView.subviews) if ([c isKindOfClass:NSControl.class]) c.enabled=YES;
    self.bpm.stringValue=t.bpm>0 ? [NSString stringWithFormat:@"%.2f",t.bpm] : @"";
    self.offset.stringValue=[NSString stringWithFormat:@"%.4f",t.offset];
    self.status.stringValue=t.locked ? @"Locked • Use detected to restore automatic analysis."
                                     : @"Saving protects your grid during reanalysis.";
    self.reset.enabled=t.locked;
    [self.bpm selectText:nil];
}
- (void)windowWillClose:(NSNotification *)note { self.request++; }
- (void)cancelOperation:(id)sender { [self close]; }
- (void)tap:(id)sender {
    double now=NSProcessInfo.processInfo.systemUptime;
    if (!self.taps || now-self.lastTap>1.6 || self.taps>=32) {
        self.firstTap=self.lastTap=now;
        self.taps=1;
        self.status.stringValue=@"Keep tapping with the beat…";
        return;
    }
    if (now-self.lastTap<.13) return;
    self.lastTap=now;
    double bpm=60*self.taps/(now-self.firstTap);
    self.taps++;
    self.bpm.stringValue=[NSString stringWithFormat:@"%.2f",bpm];
    self.status.stringValue=[NSString stringWithFormat:@"%d taps • Return to save",self.taps];
}
static double readNumber(NSTextField *field) {
    NSString *s=[field.stringValue stringByReplacingOccurrencesOfString:@"," withString:@"."];
    NSScanner *scanner=[NSScanner scannerWithString:s];
    double value;
    return [scanner scanDouble:&value] && scanner.atEnd && isfinite(value) ? value : NAN;
}
- (void)scale:(double)factor {
    double v=readNumber(self.bpm)*factor;
    if (v>=41 && v<=400) self.bpm.stringValue=[NSString stringWithFormat:@"%.2f",v];
    else self.status.stringValue=@"Enter a tempo between 41 and 400 BPM.";
    self.taps=0;
}
- (void)halve:(id)sender { [self scale:.5]; }
- (void)doubleTempo:(id)sender { [self scale:2]; }
- (void)nudge:(double)delta {
    double v=readNumber(self.offset)+delta;
    if (isfinite(v)) self.offset.stringValue=[NSString stringWithFormat:@"%.4f",fmax(0,v)];
}
- (void)earlier:(id)sender { [self nudge:-.01]; }
- (void)later:(id)sender { [self nudge:.01]; }
- (void)sendEvent:(NSEvent *)e {
    if (e.type==NSEventTypeKeyDown && self.ready) {
        NSEventModifierFlags modifiers=e.modifierFlags & (NSEventModifierFlagOption|NSEventModifierFlagControl|NSEventModifierFlagCommand);
        if (e.keyCode==49 && !modifiers) { if (!e.isARepeat) [self tap:nil]; return; }
        if ((e.keyCode==125 || e.keyCode==126) && modifiers==NSEventModifierFlagOption) {
            if (!e.isARepeat) [self scale:e.keyCode==125 ? .5 : 2];
            return;
        }
        if (e.keyCode==36 || e.keyCode==76) { [self save:nil]; return; }
    }
    [super sendEvent:e];
}
- (void)save:(id)sender {
    if (!self.ready) return;
    TempoInfo t=self.raw;
    t.bpm=round(readNumber(self.bpm)*100)/100;
    t.offset=readNumber(self.offset);
    t.locked=true;
    if (!isfinite(t.bpm) || t.bpm<41 || t.bpm>400) self.status.stringValue=@"Enter a tempo between 41 and 400 BPM.";
    else if (!isfinite(t.offset) || t.offset<0 || t.offset>=t.duration) self.status.stringValue=@"The first downbeat must be inside the track.";
    else if (saveCorrection(t)) [self close];
    else self.status.stringValue=@"Couldn’t save this beatgrid. Try again.";
}
- (void)resetGrid:(id)sender {
    if (saveCorrection(self.raw)) [self close];
    else self.status.stringValue=@"Couldn’t restore the detected grid.";
}
@end

static SanguineTempoPanel *tempoPanel;
void dj_edit_tempo(const char *path) {
    if (!path || path[0]!='/') return;
    NSString *file=@(path);
    dispatch_async(dispatch_get_main_queue(),^{
        if (!tempoPanel) tempoPanel=[SanguineTempoPanel new];
        [tempoPanel showTrack:file];
        NSInteger request=++tempoPanel.request;
        dispatch_async(analysisQueue(true),^{
            TempoInfo raw={0},t={0};
            bool ok=measurePath(file,false,&raw,&t);
            dispatch_async(dispatch_get_main_queue(),^{
                if (tempoPanel.request!=request) return;
                if (ok) [tempoPanel populate:t original:raw];
                else {
                    tempoPanel.status.enabled=YES;
                    tempoPanel.status.stringValue=@"Unable to read this audio file.";
                }
            });
        });
    });
}

void dj_reanalyze_path(const char *path) {
    if (!path || path[0]!='/') return;
    NSString *file=@(path);
    dispatch_async(analysisQueue(true),^{@autoreleasepool {
        TempoInfo raw={0},t={0};
        measurePath(file,true,&raw,&t);
    }});
}
