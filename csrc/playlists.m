// Main-thread library collections. Persist references only, never audio or search-result indexes.
#import <AppKit/AppKit.h>
#import "key_display.h"
extern void dj_edit_tempo(const char *), dj_reanalyze_path(const char *);
extern int dj_stem_prepare_path(const char *);
extern void dj_load_spotify_saved(int,const char *,const char *);
static NSArray *lists;
static NSDictionary *edits;
static NSString *file;
static uint64_t revision=1;
static NSMutableArray *selection;
static NSDictionary *record;
static BOOL damaged;
static NSArray *beforeImport;
static void openLists(void) {
    if (lists) return;
    NSString *home=getenv("HOME") ? @(getenv("HOME")) : NSHomeDirectory();
    NSString *dir=[home stringByAppendingPathComponent:@"Library/Application Support/Sanguine"];
    [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    file=[dir stringByAppendingPathComponent:@"Collections.plist"];
    NSDictionary *doc=[NSDictionary dictionaryWithContentsOfFile:file];
    damaged=[NSFileManager.defaultManager fileExistsAtPath:file] &&
        (![doc[@"lists"] isKindOfClass:NSArray.class] || ![doc[@"edits"] isKindOfClass:NSDictionary.class]);
    lists=damaged ? @[] : doc[@"lists"] ?: @[];
    edits=damaged ? @{} : doc[@"edits"] ?: @{};
    selection=[NSMutableArray array];
}
static BOOL save(NSArray *next,NSDictionary *attrs) {
    if (beforeImport) { lists=[next copy]; return YES; }
    if (damaged || ![@{@"lists":next,@"edits":attrs} writeToFile:file atomically:YES]) {
        NSLog(@"Sanguine could not save collections");
        return NO;
    }
    lists=[next copy]; edits=[attrs copy]; revision++; return YES;
}
void dj_playlist_batch_begin(void) {
    openLists();
    beforeImport=lists;
}
int dj_playlist_batch_end(void) {
    NSArray *next=lists;
    lists=beforeImport;
    beforeImport=nil;
    return lists==next || save(next,edits);
}
static NSString *identity(NSDictionary *row) {
    if ([row[@"path"] length]) return row[@"path"];
    if ([row[@"uri"] length]) return row[@"uri"];
    if ([row[@"ref"] length]) return row[@"ref"];
    return [NSString stringWithFormat:@"song:%@\n%@",row[@"artist"] ?: @"",row[@"title"]];
}
static NSString *uniqueName(NSString *name,NSInteger except) {
    NSString *base=name.length ? name : @"Playlist", *candidate=base;
    for (int n=2;;n++) {
        BOOL exists=NO;
        for (NSInteger i=0;i<lists.count;i++)
            if (i!=except && [lists[i][@"name"] caseInsensitiveCompare:candidate]==NSOrderedSame) { exists=YES; break; }
        if (!exists) return candidate;
        candidate=[NSString stringWithFormat:@"%@ (%d)",base,n];
    }
}
static BOOL replaceList(NSInteger index,NSString *name,NSArray *rows,NSString *source) {
    NSMutableArray *next=[lists mutableCopy];
    NSDictionary *list=@{@"name":uniqueName(name,index),@"rows":[rows copy],@"source":source ?: @""};
    if (index<0) [next addObject:list]; else next[index]=list;
    return save(next,edits);
}
void dj_playlist_import(NSString *sourceID,NSString *name,NSArray<NSDictionary *> *rows) {
    NSCAssert(NSThread.isMainThread,@"Playlist changes run on the main thread");
    openLists();
    if (!sourceID.length || !rows.count) return;
    NSInteger i=[lists indexOfObjectPassingTest:^BOOL(NSDictionary *list,NSUInteger j,BOOL *stop){
        return [list[@"source"] isEqual:sourceID];
    }];
    if (i!=NSNotFound && [lists[i][@"rows"] isEqual:rows] && [lists[i][@"name"] isEqual:uniqueName(name,i)]) return;
    replaceList(i==NSNotFound ? -1 : i,name,rows,sourceID);
}
uint64_t dj_lists_gen(void){openLists();return revision;}
int dj_lists_count(void){openLists();return (int)lists.count;}
int dj_list_size(int i){return (unsigned)i<lists.count ? (int)[lists[i][@"rows"] count] : 0;}
static uint64_t output(NSString *text,uint8_t *dst,size_t cap) {
    if (!cap || !text.length) return 0;
    NSUInteger n=0;
    [text getBytes:dst maxLength:cap usedLength:&n encoding:NSUTF8StringEncoding options:0 range:NSMakeRange(0,text.length) remainingRange:NULL];
    return n;
}
uint64_t dj_list_name(int i,uint8_t *dst,size_t cap) {
    return (unsigned)i<lists.count ? output(lists[i][@"name"],dst,cap) : 0;
}
// Stage the current selection before opening a native menu. Reordering preserves
// original ordinals even when a playlist contains two copies of the same song.
void dj_rows_begin(void) {openLists();[selection removeAllObjects];}
void dj_rows_add(int kind,int ordinal,const char *ref,const char *path,const char *uri,const char *vid,
                 const char *title,const char *artist,const char *genre,const char *key,float bpm,float duration) {
    [selection addObject:@{@"kind":@(kind),@"ordinal":@(ordinal),@"ref":@(ref),@"path":@(path),@"uri":@(uri),@"id":@(vid),
        @"title":@(title),@"artist":@(artist),@"genre":@(genre),@"key":@(key),@"bpm":@(bpm),@"duration":@(duration)}];
}
static NSArray *selectedRows(void) {
    NSMutableArray *rows=[NSMutableArray array];
    for (NSDictionary *r in selection) {
        NSMutableDictionary *row=[r mutableCopy];
        [row removeObjectForKey:@"ordinal"];
        row[@"ref"]=identity(row);
        [rows addObject:row];
    }
    return rows;
}
int dj_list_drop(int dest,int insertion) {
    if ((unsigned)dest>=lists.count || !selection.count) return 0;
    NSMutableArray *rows=[lists[dest][@"rows"] mutableCopy];
    NSArray *add=selectedRows();
    if (insertion>=0) {
        if (insertion>rows.count) return 0;
        NSMutableIndexSet *idx=[NSMutableIndexSet indexSet];
        for (NSDictionary *row in selection) {
            NSInteger j=[row[@"ordinal"] integerValue];
            if ((NSUInteger)j>=rows.count || ![identity(rows[j]) isEqual:identity(row)]) return 0;
            [idx addIndex:j];
        }
        add=[rows objectsAtIndexes:idx];
        insertion-=[idx countOfIndexesInRange:NSMakeRange(0,insertion)];
        [rows removeObjectsAtIndexes:idx];
    } else insertion=(int)rows.count;
    [rows insertObjects:add atIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(insertion,add.count)]];
    if ([rows isEqual:lists[dest][@"rows"]]) return 1;
    return replaceList(dest,lists[dest][@"name"],rows,nil);
}
int dj_list_remove(int i) {
    if ((unsigned)i>=lists.count) return NO;
    NSMutableArray *rows=[lists[i][@"rows"] mutableCopy];
    NSMutableIndexSet *idx=[NSMutableIndexSet indexSet];
    for (NSDictionary *r in selection) {
        NSInteger j=[r[@"ordinal"] integerValue];
        if ((NSUInteger)j>=rows.count || ![identity(rows[j]) isEqual:identity(r)]) return NO;
        [idx addIndex:j];
    }
    [rows removeObjectsAtIndexes:idx];
    return replaceList(i,lists[i][@"name"],rows,nil);
}
int dj_list_row(int i,int j) {
    record=(unsigned)j<dj_list_size(i) ? lists[i][@"rows"][j] : nil;
    return [record[@"kind"] intValue];
}
float dj_row_value(int field) {return [record[field ? @"duration":@"bpm"] floatValue];}
uint64_t dj_row_field(int field,uint8_t *dst,size_t cap) {
    NSString *key=@[@"title",@"artist",@"genre",@"path",@"uri",@"id",@"key",@"ref"][field];
    if (field==7) return output(identity(record),dst,cap);
    return output(record[key],dst,cap);
}
int dj_track_attrs(const char *ref) {
    openLists();
    record=edits[@(ref)];
    return record ? 1+[record[@"color"] intValue] : 0;
}
// Corrections live separately from provider snapshots. Spotify IDs remain
// stable if a sync later finds (or loses) a local file.
static NSString *mixID(NSString *ref, NSString *uri) {
    NSString *idString=([uri hasPrefix:@"spotify:track:"] || [uri hasPrefix:@"https://www.youtube.com/"]) ? uri : ref;
    return [@"mix:" stringByAppendingString:idString ?: @""];
}
int dj_mix_attrs(const char *ref,const char *uri) {
    openLists();
    record=edits[mixID(@(ref),@(uri))];
    return record!=nil;
}
void dj_mix_override(const char *ref,const char *uri,float *bpm,int *num,int *major) {
    openLists();
    NSDictionary *v=edits[mixID(@(ref),@(uri))];
    *bpm=[v[@"bpm"] floatValue];
    *num=[v[@"key"] intValue];
    *major=[v[@"key"] hasSuffix:@"B"];
}
static double parseBPM(NSString *text) {
    NSString *s=[text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (!s.length) return 0;
    s=[s stringByReplacingOccurrencesOfString:@"," withString:@"."];
    if ([s rangeOfString:@"^[0-9]{2,3}([.][0-9]{1,2})?$" options:NSRegularExpressionSearch].location==NSNotFound) return -1;
    double n=s.doubleValue;
    return n>=41 && n<=400 ? n : -1;
}
static int saveMix(NSString *identifier,double bpm,NSString *key) {
    NSMutableDictionary *next=edits.mutableCopy;
    NSMutableDictionary *values=[NSMutableDictionary new];
    if (bpm>0) values[@"bpm"]=@(bpm);
    if (key.length) values[@"key"]=key;
    if (values.count) next[identifier]=values;
    else [next removeObjectForKey:identifier];
    return save(lists,next) ? 9 : -2;
}
static int editMix(NSDictionary *row,BOOL allowTempo) {
    NSString *identifier=mixID(identity(row),row[@"uri"]);
    NSDictionary *v=edits[identifier];
    NSAlert *a=[NSAlert new];
    a.messageText=allowTempo ? @"Edit BPM & Key" : @"Edit Key";
    a.informativeText=[NSString stringWithFormat:@"%@\n%@Changes apply the next time you load the track.",
        row[@"title"],allowTempo ? @"Leave BPM blank to use automatic analysis. " : @""];
    NSView *panel=[[NSView alloc] initWithFrame:NSMakeRect(0,0,316,allowTempo?76:38)];
    NSTextField *tempo=[NSTextField textFieldWithString:[v[@"bpm"] stringValue] ?: @""];
    if (allowTempo) {
        NSTextField *label=[NSTextField labelWithString:@"BPM"];
        label.frame=NSMakeRect(0,47,52,18); [panel addSubview:label];
        tempo.placeholderString=@"Automatic";
        tempo.frame=NSMakeRect(60,43,252,26); [panel addSubview:tempo];
        [tempo setAccessibilityLabel:@"BPM"];
    }
    NSTextField *label=[NSTextField labelWithString:@"Key"];
    label.frame=NSMakeRect(0,10,52,18); [panel addSubview:label];
    NSPopUpButton *keys=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(56,4,260,28) pullsDown:NO];
    [keys setAccessibilityLabel:@"Musical key"];
    [keys addItemWithTitle:@"Automatic"];
    NSArray *notes=@[@"A♭ minor",@"E♭ minor",@"B♭ minor",@"F minor",@"C minor",@"G minor",@"D minor",@"A minor",@"E minor",@"B minor",@"F♯ minor",@"C♯ minor",
                     @"B major",@"F♯ major",@"D♭ major",@"A♭ major",@"E♭ major",@"B♭ major",@"F major",@"C major",@"G major",@"D major",@"A major",@"E major"];
    for (int i=0;i<24;i++) {
        NSString *key=[NSString stringWithFormat:@"%d%@",1+i%12,i<12?@"A":@"B"];
        [keys addItemWithTitle:[NSString stringWithFormat:@"%@   ·   %@",sgDisplayKey(key),notes[i]]];
        keys.lastItem.representedObject=key;
        if ([v[@"key"] isEqual:key]) [keys selectItem:keys.lastItem];
    }
    [panel addSubview:keys];
    a.accessoryView=panel;
    [a addButtonWithTitle:@"Save"]; [a addButtonWithTitle:@"Cancel"];
    a.window.initialFirstResponder=allowTempo ? (NSView *)tempo : keys;
    while ([a runModal]==NSAlertFirstButtonReturn) {
        double bpm=parseBPM(tempo.stringValue);
        if (bpm>=0) return saveMix(identifier,bpm,keys.indexOfSelectedItem>0 ? keys.selectedItem.representedObject : nil);
        a.informativeText=@"Enter 41–400 BPM with up to two decimal places, or leave it blank for automatic analysis.";
        [tempo selectText:nil];
    }
    return 0;
}

static void updateAttrs(NSDictionary *values) {
    NSMutableDictionary *next=[edits mutableCopy];
    for (NSDictionary *row in selection) {
        NSString *key=identity(row);
        NSMutableDictionary *entry=[next[key] mutableCopy] ?: [NSMutableDictionary dictionary];
        [entry addEntriesFromDictionary:values];
        next[key]=entry;
    }
    if (!save(lists,next)) NSBeep();
}

@interface SGMenuChoice : NSObject
@property NSInteger code;
@end
@implementation SGMenuChoice
- (void)choose:(NSMenuItem *)item {self.code=item.tag;}
@end
static NSMenuItem *item(NSMenu *menu,NSString *title,int code,SGMenuChoice *owner) {
    NSMenuItem *it=[menu addItemWithTitle:title action:@selector(choose:) keyEquivalent:@""];
    it.target=owner; it.tag=code;
    return it;
}
static int popup(NSMenu *menu,SGMenuChoice *owner) {
    [menu popUpMenuPositioningItem:nil atLocation:NSEvent.mouseLocation inView:nil];
    return (int)owner.code;
}
static NSArray *prompt(NSString *title,NSArray *labels,NSArray *values) {
    NSAlert *a=[NSAlert new]; a.messageText=title;
    NSView *panel=[[NSView alloc] initWithFrame:NSMakeRect(0,0,350,34*labels.count)];
    NSMutableArray *fields=[NSMutableArray array];
    for (NSInteger i=0;i<labels.count;i++) {
        CGFloat y=34*(labels.count-i-1);
        NSTextField *label=[NSTextField labelWithString:labels[i]];
        label.frame=NSMakeRect(0,y+4,60,20); [panel addSubview:label];
        NSTextField *f=[NSTextField textFieldWithString:values[i]];
        f.frame=NSMakeRect(60,y,290,26); [panel addSubview:f]; [fields addObject:f];
    }
    a.accessoryView=panel;
    [a addButtonWithTitle:@"Save"];[a addButtonWithTitle:@"Cancel"];
    a.window.initialFirstResponder=fields.firstObject;
    if ([a runModal]!=NSAlertFirstButtonReturn) return nil;
    NSMutableArray *result=[NSMutableArray array];
    for (NSTextField *f in fields) [result addObject:[f.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]];
    return [result[0] length] ? result : nil;
}
static int createList(BOOL add) {
    NSArray *values=prompt(@"New playlist",@[@"Name"],@[@""]);
    if (!values) return -1;
    return replaceList(-1,values[0],add ? selectedRows() : @[],nil) ? (int)lists.count-1 : -2;
}
int dj_list_manage(int i) {
    openLists();
    if (i<0) return createList(NO);
    if (i>=lists.count) return -1;
    NSMenu *m=[NSMenu new]; SGMenuChoice *owner=[SGMenuChoice new];
    item(m,@"Rename Playlist…",1,owner);
    item(m,@"Duplicate Playlist",2,owner);
    if (i>0) item(m,@"Move Up",4,owner);
    if (i+1<lists.count) item(m,@"Move Down",5,owner);
    [m addItem:NSMenuItem.separatorItem]; item(m,@"Delete Playlist…",3,owner);
    NSString *name=lists[i][@"name"]; NSArray *rows=lists[i][@"rows"];
    int action=popup(m,owner);
    if (action==1) {
        NSArray *values=prompt(@"Rename playlist",@[@"Name"],@[name]);
        if (values) return replaceList(i,values[0],rows,nil) ? i : -2;
    } else if (action==2) return replaceList(-1,name,rows,nil) ? (int)lists.count-1 : -2;
    else if (action==3) {
        NSAlert *a=[NSAlert new]; a.messageText=[NSString stringWithFormat:@"Delete “%@”?",name];
        a.informativeText=@"Your audio files will stay on disk.";
        [a addButtonWithTitle:@"Cancel"]; [a addButtonWithTitle:@"Delete Playlist"];
        if ([a runModal]==NSAlertSecondButtonReturn) {
            NSMutableArray *next=[lists mutableCopy]; [next removeObjectAtIndex:i];
            return save(next,edits) ? -3 : -2;
        }
    } else if (action==4 || action==5) {
        int to=i+(action==4?-1:1);
        NSMutableArray *next=[lists mutableCopy];[next exchangeObjectAtIndex:i withObjectAtIndex:to];
        return save(next,edits) ? to : -2;
    }
    return -1;
}
// Dual Browse uses the same metadata corrections as the main track list.
NSDictionary *dj_browser_row(NSDictionary *row) {
    openLists();
    NSString *ref=identity(row);
    NSDictionary *details=edits[ref], *mix=edits[mixID(ref,row[@"uri"])];
    if (!details && !mix) return row;
    NSMutableDictionary *next=row.mutableCopy;
    if (details) [next addEntriesFromDictionary:details];
    if (mix) [next addEntriesFromDictionary:mix];
    return next;
}
NSArray *dj_browser_lists(void) { openLists(); return [lists copy]; }
extern void dj_browse_track(NSDictionary *) __attribute__((weak_import));
extern int dj_mix_enqueue(const char *,const char *,const char *,const char *) __attribute__((weak_import));
extern void dj_open_mix(void) __attribute__((weak_import));

int dj_track_menu(int active,int tempo) {
    NSDictionary *r=selection.firstObject;
    if (!r) return 0;
    NSString *path=r[@"path"];
    BOOL single=selection.count==1,local=path.length && [NSFileManager.defaultManager isReadableFileAtPath:path];
    BOOL allowTempo=!local || [r[@"kind"] intValue]==2;
    if (tempo) {
        if (allowTempo || tempo==2) return editMix(r,allowTempo);
        dj_edit_tempo(path.fileSystemRepresentation);
        return 0;
    }
    NSMenu *m=[NSMenu new]; SGMenuChoice *owner=[SGMenuChoice new];
    if (single) {
        for (int d=1;d<=4;d++) item(m,[NSString stringWithFormat:@"Load to Deck %d",d],d,owner);
        [m addItem:NSMenuItem.separatorItem];
    }
    item(m,@"New Playlist from Selection…",10,owner);
    if (lists.count) {
        NSMenu *sub=[NSMenu new]; item(m,@"Add to Playlist",0,owner).submenu=sub;
        for (int i=0;i<lists.count;i++) item(sub,lists[i][@"name"],100+i,owner);
    }
    if (single) {
        if (dj_browse_track) item(m,@"Find Matches in Dual Browse…",18,owner);
        item(m,@"Edit Track Info…",11,owner);
        item(m,allowTempo ? @"Edit BPM & Key…" : @"Edit Key…",17,owner);
    }
    NSMenu *colors=[NSMenu new];item(m,@"Track Colour",0,owner).submenu=colors;
    NSArray *names=@[@"None",@"Red",@"Orange",@"Yellow",@"Green",@"Blue",@"Purple"];
    for(int i=0;i<names.count;i++) item(colors,names[i],20+i,owner);
    BOOL allLocal=YES;
    for (NSDictionary *row in selection) if (![row[@"path"] length]) { allLocal=NO; break; }
    if (allLocal && dj_mix_enqueue && dj_open_mix) item(m,@"Queue for Automix",19,owner);
    if (!single && allLocal) {
        item(m,@"Reanalyse Selected Tracks",13,owner);
        item(m,@"Prepare Stems for Selection",14,owner);
    }
    if (single && local) {
        [m addItem:NSMenuItem.separatorItem];
        item(m,@"Edit BPM & Beatgrid…",12,owner);
        item(m,@"Reanalyse Track",13,owner);
        item(m,@"Prepare Stems",14,owner);
        item(m,@"Show in Finder",15,owner);
    }
    if (active>=0 || [r[@"kind"] intValue]==0) {
        [m addItem:NSMenuItem.separatorItem];
        item(m,active>=0 ? @"Remove from Playlist" : @"Remove from Library…",16,owner);
    }
    int action=popup(m,owner);
    if (action>=100) return dj_list_drop(action-100,-1) ? 6 : -2;
    if (action>=20) {updateAttrs(@{@"color":@(action-20)});return 0;}
    switch(action) {
        case 10: {int idx=createList(YES);return idx>=0 ? 100+idx : idx;}
        case 11: {
            NSArray *v=prompt(@"Edit track in Sanguine",@[@"Title",@"Artist",@"Genre"],@[r[@"title"],r[@"artist"],r[@"genre"]]);
            if (v) updateAttrs(@{@"title":v[0],@"artist":v[1],@"genre":v[2]});
            break;
        }
        case 18: if (dj_browse_track) dj_browse_track(r); break;
        case 19: {
            if (!dj_mix_enqueue || !dj_open_mix) break;
            NSUInteger added=0;
            for (NSDictionary *row in selection) {
                if (dj_mix_enqueue([row[@"path"] fileSystemRepresentation],[row[@"title"] UTF8String],
                    [row[@"artist"] UTF8String],[row[@"genre"] UTF8String])) added++;
            }
            dj_open_mix();
            if (added!=selection.count) {
                NSAlert *alert=[NSAlert new];
                alert.messageText=[NSString stringWithFormat:@"Queued %lu of %lu tracks",added,selection.count];
                alert.informativeText=@"Check the local files and available queue space.";
                [alert runModal];
            }
            break;
        }
        case 17: return editMix(r,allowTempo);
        case 12: dj_edit_tempo(path.fileSystemRepresentation);break;
        case 13:
            for (NSDictionary *row in selection) dj_reanalyze_path([row[@"path"] fileSystemRepresentation]);
            break;
        case 14:
            for (NSDictionary *row in selection) if (!dj_stem_prepare_path([row[@"path"] fileSystemRepresentation])) return -5;
            return 7;
        case 15: [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:path]]];break;
        case 16: return active<0 ? 5 : dj_list_remove(active) ? 8 : -2;
        default: return action;
    }
    return 0;
}

// A linked file can live outside the folders monitored by the scanner.
// Re-register those paths when their playlist is opened, off the UI thread.
extern void dj_lib_add_local_file(const char *);
void dj_list_register(int i) {
    if ((unsigned)i>=lists.count) return;
    NSArray *rows=lists[i][@"rows"];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{ @autoreleasepool {
        for (NSDictionary *row in rows) {
            NSString *path=row[@"path"];
            if (![path hasPrefix:@"/"] || [path lengthOfBytesUsingEncoding:NSUTF8StringEncoding]>=512) continue;
            BOOL directory=NO;
            if ([NSFileManager.defaultManager fileExistsAtPath:path isDirectory:&directory] && !directory)
                dj_lib_add_local_file(path.fileSystemRepresentation);
        }
    } });
}
