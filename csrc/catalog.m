// Playlist imports and per-bank sampler storage. No audio is sent to a provider.
#import <AppKit/AppKit.h>
#include <stdint.h>
extern void dj_assign_local(int,const char *,const char *);
extern void dj_restore_remote_pad(int,const char *,const char *);

static NSString *supportPath(NSString *file) {
    NSString *folder=[@(getenv("HOME")) stringByAppendingPathComponent:@"Library/Application Support/Sanguine"];
    [NSFileManager.defaultManager createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:nil error:nil];
    return [folder stringByAppendingPathComponent:file];
}

static BOOL isSound(NSString *url) {
    NSURL *u=[NSURL URLWithString:url];
    return [u.scheme isEqual:@"https"] && [u.host isEqual:@"www.myinstants.com"] &&
        [u.path hasPrefix:@"/media/sounds/"] && [u.pathExtension.lowercaseString isEqual:@"mp3"];
}

// The request sequence keeps out-of-order worker completions from overwriting a newer assignment.
static uint64_t saved[32];
void dj_save_sample(int slot,uint64_t sequence,const char *url,const char *name) {
    if ((unsigned)slot>=32 || (slot<8 && sequence==1)) return;
    @autoreleasepool {
        NSString *path=[NSString stringWithUTF8String:url], *title=[NSString stringWithUTF8String:name];
        if (!title || (![path hasPrefix:@"/"] && !isSound(path))) return;
        @synchronized (NSProcessInfo.processInfo) {
            if (sequence<=saved[slot]) return;
            saved[slot]=sequence;
            NSString *file=supportPath(@"Samples.plist");
            NSMutableDictionary *banks=[NSMutableDictionary dictionaryWithContentsOfFile:file] ?: [NSMutableDictionary new];
            banks[@(slot).stringValue]=@[path,title];
            [banks writeToFile:file atomically:YES];
        }
    }
}

void dj_restore_banks(void) {
    @autoreleasepool {
        NSDictionary *banks=[NSDictionary dictionaryWithContentsOfFile:supportPath(@"Samples.plist")];
        for (int i=0;i<32;i++) {
            NSArray *entry=banks[@(i).stringValue];
            if (![entry isKindOfClass:NSArray.class] || entry.count!=2 ||
                ![entry[0] isKindOfClass:NSString.class] || ![entry[1] isKindOfClass:NSString.class]) continue;
            NSString *path=entry[0];
            if ([path hasPrefix:@"/"] && [NSFileManager.defaultManager isReadableFileAtPath:path])
                dj_assign_local(i,path.fileSystemRepresentation,[entry[1] UTF8String]);
            else if (isSound(path)) dj_restore_remote_pad(i,path.UTF8String,[entry[1] UTF8String]);
        }
    }
}

void dj_pick_sample(int pad) {
    if ((unsigned)pad>=32) return;
    NSOpenPanel *panel=[NSOpenPanel openPanel];
    panel.allowedFileTypes=@[@"wav",@"mp3",@"aiff",@"flac",@"aac",@"ogg",@"m4a",@"opus",@"aif"];
    panel.message=[NSString stringWithFormat:@"Assign local sound to bank %c · pad %d",'A'+pad/8,1+pad%8];
    [panel beginWithCompletionHandler:^(NSModalResponse result){
        if (result==NSModalResponseOK)
            dj_assign_local(pad,panel.URL.fileSystemRepresentation,panel.URL.lastPathComponent.stringByDeletingPathExtension.UTF8String);
    }];
}

#import "library.h"
extern int dj_deck_is_playing(int), dj_deck_is_loading(int);
extern void dj_deck_load_file(int,const char *,const char *,const char *,const char *);
extern void dj_lib_add_local_file(const char *);

static NSString *clean(NSString *s) {
    return [s isKindOfClass:NSString.class] ? [s stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] : @"";
}

static NSString *identity(NSString *s) {
    NSString *folded=[clean(s).lowercaseString stringByFoldingWithOptions:NSDiacriticInsensitiveSearch locale:nil];
    return [[folded componentsSeparatedByCharactersInSet:NSCharacterSet.alphanumericCharacterSet.invertedSet] componentsJoinedByString:@""];
}

static BOOL playablePath(NSString *path) {
    BOOL directory=NO;
    return [path hasPrefix:@"/"] && [@[@"mp3",@"mp4",@"aac",@"m4a",@"wav",@"flac",@"aiff",@"aif",@"ogg",@"opus",@"alac",@"caf"] containsObject:path.pathExtension.lowercaseString] &&
        [NSFileManager.defaultManager fileExistsAtPath:path isDirectory:&directory] && !directory &&
        [NSFileManager.defaultManager isReadableFileAtPath:path];
}

extern void dj_playlist_import(NSString *sourceID,NSString *name,NSArray<NSDictionary *> *rows);

static void publishCatalog(NSString *name,NSArray *songs) {
    if (name.length && songs.count)
        dj_playlist_import([@"catalog:" stringByAppendingString:name],name,songs);
}

static BOOL validVideoID(NSString *value) {
    return value.length==11 && [value rangeOfString:@"[^A-Za-z0-9_-]" options:NSRegularExpressionSearch].location==NSNotFound;
}

static NSString *spotifyResource(NSString *input);

static NSMutableDictionary *appendSong(NSMutableArray *out, NSString *name, NSString *artist, NSString *location, NSURL *dir) {
    NSString *path=clean(location), *uri=nil, *videoID=nil;
    if ([path hasPrefix:@"file:"]) {
        NSURL *url=[NSURL URLWithString:path];
        path=(!url.host.length || [url.host isEqual:@"localhost"]) ? url.path : @"";
    } else if ([path containsString:@"://"] || [path hasPrefix:@"spotify:"]) {
        NSString *resource=spotifyResource(path);
        if ([resource hasPrefix:@"track/"]) uri=[@"spotify:track:" stringByAppendingString:resource.lastPathComponent];
        NSURLComponents *link=[NSURLComponents componentsWithString:path];
        if ([link.host.lowercaseString isEqual:@"youtu.be"]) videoID=link.path.lastPathComponent;
        if ([@[@"youtube.com",@"www.youtube.com",@"music.youtube.com",@"m.youtube.com"] containsObject:link.host.lowercaseString])
            for (NSURLQueryItem *q in link.queryItems) if ([q.name isEqual:@"v"]) videoID=q.value;
        if (validVideoID(videoID)) uri=[@"https://www.youtube.com/watch?v=" stringByAppendingString:videoID];
        path=@""; // Remote identifiers never grant access to local files.
    } else if (path.length && ![path hasPrefix:@"/"]) {
        path=[dir.path stringByAppendingPathComponent:path].stringByStandardizingPath;
    }
    NSString *title=clean(name);
    if (!title.length) title=path.lastPathComponent.stringByDeletingPathExtension;
    if (!title.length && uri.length) title=uri;
    if (!title.length || out.count>=20000) return nil;
    BOOL local=playablePath(path);
    NSMutableDictionary *row=[@{@"title":title,@"artist":clean(artist),@"path":local?path:@"",
        @"kind":local?@0:validVideoID(videoID)?@1:uri?@2:@3} mutableCopy];
    if (uri) row[@"uri"]=uri;
    if (validVideoID(videoID)) row[@"id"]=videoID;
    [out addObject:row];
    return row;
}

static NSArray *columns(NSString *line, unichar delimiter) {
    NSMutableArray *fields=[NSMutableArray array];
    NSMutableString *v=[NSMutableString string];
    BOOL quote=NO;
    for (NSUInteger i=0;i<line.length;i++) {
        unichar ch=[line characterAtIndex:i];
        if (ch=='"') {
            if (quote && i+1<line.length && [line characterAtIndex:i+1]=='"') {
                [v appendString:@"\""]; i++;
            } else quote=!quote;
        } else if (ch==delimiter && !quote) {
            [fields addObject:clean(v)]; v=[NSMutableString string];
        } else [v appendFormat:@"%C",ch];
    }
    if (quote) return @[];
    [fields addObject:clean(v)];
    return fields;
}

static NSArray *readPlaylist(NSURL *file) {
    NSNumber *size;
    if (![file getResourceValue:&size forKey:NSURLFileSizeKey error:nil] || size.longLongValue>32*1024*1024) return @[];
    NSMutableArray *out=[NSMutableArray array];
    NSURL *dir=file.URLByDeletingLastPathComponent;
    NSString *ext=file.pathExtension.lowercaseString;
    if ([ext isEqual:@"xml"] || [ext isEqual:@"plist"]) {
        NSDictionary *music=[NSDictionary dictionaryWithContentsOfURL:file];
        NSDictionary *tracks=music[@"Tracks"];
        if (![tracks isKindOfClass:NSDictionary.class]) return @[];
        NSArray *lists=music[@"Playlists"];
        NSArray *keys=tracks.allKeys;
        if ([lists isKindOfClass:NSArray.class] && lists.count==1 && [lists[0] isKindOfClass:NSDictionary.class]) {
            NSArray *items=lists[0][@"Playlist Items"];
            if ([items isKindOfClass:NSArray.class]) {
                NSMutableArray *order=[NSMutableArray array];
                for (id item in items) if ([item isKindOfClass:NSDictionary.class] && item[@"Track ID"])
                    [order addObject:[item[@"Track ID"] description]];
                keys=order;
            }
        }
        for (NSString *key in keys) {
            NSDictionary *row=tracks[key];
            if ([row isKindOfClass:NSDictionary.class])
                appendSong(out,row[@"Name"],row[@"Artist"],row[@"Location"],dir);
        }
        return out;
    }
    NSString *body=[NSString stringWithContentsOfURL:file usedEncoding:NULL error:nil];
    if (!body.length) return @[];
    NSArray *lines=[body componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet];
    if ([ext hasPrefix:@"m3u"]) {
        NSString *name=@"", *artist=@"";
        for (NSString *line in lines) {
            NSString *v=clean(line);
            if ([v hasPrefix:@"#EXTINF:"] && [v containsString:@","]) {
                name=[v substringFromIndex:[v rangeOfString:@","].location+1];
                NSRange split=[name rangeOfString:@" - "];
                if (split.location!=NSNotFound) {
                    artist=[name substringToIndex:split.location];
                    name=[name substringFromIndex:NSMaxRange(split)];
                }
            } else if (v.length && ![v hasPrefix:@"#"]) {
                appendSong(out,name,artist,v,dir);
                artist=name=@"";
            }
        }
    } else {
        NSString *first=lines.firstObject;
        unichar sep=[first containsString:@"\t"]?'\t':[first containsString:@";"]?';':',';
        NSArray *header=columns(first,sep);
        NSInteger title=-1, artist=-1, path=-1, uri=-1, tempo=-1, keyCol=-1, mode=-1, genres=-1, duration=-1;
        for (NSUInteger i=0;i<header.count;i++) {
            NSString *key=identity(header[i]);
            if ([@[@"name",@"title",@"trackname",@"tracktitle",@"song",@"songname",@"track"] containsObject:key]) title=i;
            if ([@[@"artist",@"artists",@"artistname",@"artistnames",@"trackartist",@"trackartists"] containsObject:key]) artist=i;
            if ([@[@"uri",@"trackuri",@"trackurl",@"spotifyuri",@"url"] containsObject:key]) uri=i;
            if ([@[@"tempo",@"bpm"] containsObject:key]) tempo=i;
            if ([key isEqual:@"key"]) keyCol=i;
            if ([key isEqual:@"mode"]) mode=i;
            if ([key isEqual:@"durationms"]) duration=i;
            if ([@[@"genre",@"genres"] containsObject:key]) genres=i;
            if ([@[@"location",@"path",@"filepath",@"file"] containsObject:key]) path=i;
        }
        if (title<0 && path<0 && uri<0) return @[];
        for (NSUInteger i=1; i<lines.count && out.count<20000; i++) @autoreleasepool {
            NSArray *row=columns(lines[i],sep);
            if (row.count!=header.count) continue;
            NSString *location=path>=0?row[path]:@"";
            if (!location.length && uri>=0 && ([row[uri] containsString:@"://"] || [row[uri] hasPrefix:@"spotify:"])) location=row[uri];
            NSMutableDictionary *song=appendSong(out,title<0?@"":row[title],artist<0?@"":row[artist],location,dir);
            if (tempo>=0 && [row[tempo] doubleValue]>20 && [row[tempo] doubleValue]<=400) song[@"bpm"]=@([row[tempo] doubleValue]);
            if (genres>=0) song[@"genre"]=row[genres];
            if (duration>=0 && [row[duration] doubleValue]>0) song[@"duration"]=@([row[duration] doubleValue]/1000);
            if (keyCol>=0) {
                NSString *key=[row[keyCol] uppercaseString];
                if ([key rangeOfString:@"^([1-9]|1[0-2])[AB]$" options:NSRegularExpressionSearch].location!=NSNotFound)
                    song[@"key"]=key;
                else if (mode>=0 && [@[@"0",@"1"] containsObject:row[mode]] &&
                         [key rangeOfString:@"^([0-9]|1[01])$" options:NSRegularExpressionSearch].location!=NSNotFound) {
                    // Spotify pitch class starts at C. Convert mode 0/1 to Camelot minor/major.
                    BOOL major=[row[mode] intValue]==1;
                    int number=(key.intValue*7+(major?7:4))%12+1;
                    song[@"key"]=[NSString stringWithFormat:@"%d%@",number,major?@"B":@"A"];
                }
            }
        }
    }
    return out;
}

static NSString *matchKey(NSString *artist, NSString *title) {
    return [NSString stringWithFormat:@"%@/%@",identity(artist),identity(title)];
}
static NSArray *resolveSongs(NSArray *songs) {
    LibraryTrack *lib=calloc(4096,sizeof *lib);
    if (!lib) return songs;
    int count=dj_library_snapshot(lib,4096);
    NSMutableDictionary *lookup=[NSMutableDictionary dictionary];
    for (int i=0;i<count;i++) {
        NSString *key=matchKey(@(lib[i].artist),@(lib[i].title));
        NSString *path=@(lib[i].path);
        if (lookup[key] && ![lookup[key] isEqual:path]) lookup[key]=@"";
        else if (path) lookup[key]=path;
    }
    free(lib);
    NSMutableArray *output=[NSMutableArray array];
    for (NSDictionary *song in songs) {
        if (![song isKindOfClass:NSDictionary.class] || !clean(song[@"title"]).length) continue;
        NSString *artist=clean(song[@"artist"]), *title=clean(song[@"title"]);
        NSString *path=clean(song[@"path"]);
        if (!playablePath(path)) path=artist.length ? lookup[matchKey(artist,title)] : @"";
        NSMutableDictionary *result=song.mutableCopy;
        result[@"title"]=title;
        result[@"artist"]=artist;
        result[@"path"]=playablePath(path)?path:@"";
        if (![result[@"kind"] intValue]) result[@"kind"]=[result[@"path"] length]?@0:@3;
        else if ([result[@"kind"] intValue]==3 && [result[@"path"] length]) result[@"kind"]=@0;
        [output addObject:result];
    }
    return output;
}

#import "spotify_sync.h"

@interface PlaylistWindow : NSObject <NSTableViewDataSource,NSTableViewDelegate>
@end
@implementation PlaylistWindow {
    NSPanel *panel;
    NSTableView *table;
    NSSearchField *search;
    NSTextField *status;
    NSPopUpButton *selector;
    NSMutableDictionary *lists;
    NSArray *visible;
}
- (NSInteger)numberOfRowsInTableView:(NSTableView *)view { return visible.count; }
- (id)tableView:(NSTableView *)view objectValueForTableColumn:(NSTableColumn *)c row:(NSInteger)i {
    NSDictionary *row=visible[i];
    if ([c.identifier isEqual:@"path"]) return [row[@"path"] length]?@"Ready":@"Link a file";
    return row[c.identifier];
}
- (void)refresh:(id)sender {
    NSString *q=clean(search.stringValue);
    NSArray *items=lists[selector.titleOfSelectedItem ?: @""] ?: @[];
    NSMutableArray *results=[NSMutableArray array];
    int matched=0;
    for (NSDictionary *item in items) {
        if (q.length && ![item[@"title"] localizedCaseInsensitiveContainsString:q] &&
            ![item[@"artist"] localizedCaseInsensitiveContainsString:q]) continue;
        [results addObject:item];
        if ([item[@"path"] length]) matched++;
    }
    visible=results;
    [table deselectAll:nil];
    [table reloadData];
    status.stringValue=items.count ? [NSString stringWithFormat:@"%d of %lu ready · Select a track to load or link a file.",matched,visible.count] :
        @"Import an Apple Music XML, CSV, text or M3U playlist to match tracks on this Mac.";
}
- (void)selectList:(NSString *)name {
    [selector removeAllItems];
    [selector addItemsWithTitles:[lists.allKeys sortedArrayUsingSelector:@selector(localizedStandardCompare:)]];
    if (name.length) [selector selectItemWithTitle:name];
    [self refresh:nil];
}
- (void)storeList:(NSArray *)songs named:(NSString *)base {
    if (!songs.count) {status.stringValue=@"No tracks found. Check your file format, column headings and the 32 MB file limit.";return;}
    NSString *name=base;
    for (int n=2;lists[name];n++) name=[NSString stringWithFormat:@"%@ (%d)",base,n];
    lists[name]=songs;
    BOOL ok=[lists writeToFile:supportPath(@"Playlists.plist") atomically:YES];
    publishCatalog(name,songs);
    [self selectList:name];
    if (!ok) status.stringValue=@"Could not save this playlist. Check free space and permissions.";
}
- (void)fromMusic:(NSButton *)sender {
    if (![NSRunningApplication runningApplicationsWithBundleIdentifier:@"com.apple.Music"].count) {
        status.stringValue=@"Open Music and select tracks, then click From Music again.";
        return;
    }
    status.stringValue=@"Reading the selected tracks in Music…";
    sender.enabled=NO;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{
        NSString *script=[NSBundle.mainBundle pathForResource:@"MusicSelection" ofType:@"js"];
        NSTask *task=[NSTask new];
        task.executableURL=[NSURL fileURLWithPath:@"/usr/bin/osascript"];
        task.arguments=@[@"-l",@"JavaScript",script ?: @""];
        NSPipe *out=[NSPipe pipe];
        task.standardOutput=out;
        NSArray *songs=nil;
        if (script && [task launchAndReturnError:nil]) {
            NSData *data=[out.fileHandleForReading readDataToEndOfFile];
            [task waitUntilExit];
            id rows=data.length?[NSJSONSerialization JSONObjectWithData:data options:0 error:nil]:nil;
            if (!task.terminationStatus && [rows isKindOfClass:NSArray.class]) songs=resolveSongs(rows);
        }
        dispatch_async(dispatch_get_main_queue(),^{
            sender.enabled=YES;
            if (songs.count) [self storeList:songs named:@"Music selection"];
            else self->status.stringValue=songs?@"Select tracks in Music and try again.":@"Could not read Music. Check Automation permissions or import an exported playlist.";
        });
    });
}
- (void)importList:(id)sender {
    NSOpenPanel *open=[NSOpenPanel openPanel];
    open.allowedFileTypes=@[@"m3u",@"m3u8",@"txt",@"csv",@"tsv",@"xml",@"plist"];
    [open beginSheetModalForWindow:panel completionHandler:^(NSModalResponse result){
        if (result!=NSModalResponseOK) return;
        self->status.stringValue=@"Matching local audio…";
        NSURL *url=open.URL;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{
            NSArray *songs=resolveSongs(readPlaylist(url));
            dispatch_async(dispatch_get_main_queue(),^{
                [self storeList:songs named:url.lastPathComponent.stringByDeletingPathExtension];
            });
        });
    }];
}
- (void)linkFile:(id)sender {
    NSInteger i=table.selectedRow;
    if (i<0) {status.stringValue=@"Select a track to link.";return;}
    NSString *name=selector.titleOfSelectedItem;
    NSDictionary *song=visible[i];
    NSUInteger j=[lists[name] indexOfObjectIdenticalTo:song];
    if (j==NSNotFound) return;
    NSOpenPanel *open=[NSOpenPanel openPanel];
    open.allowedFileTypes=@[@"wav",@"mp3",@"aiff",@"flac",@"aac",@"ogg",@"m4a",@"opus",@"aif"];
    [open beginSheetModalForWindow:panel completionHandler:^(NSModalResponse result){
        if (result!=NSModalResponseOK) return;
        NSMutableDictionary *row=song.mutableCopy;
        row[@"path"]=open.URL.path;
        row[@"kind"]=@0;
        NSMutableArray *rows=[self->lists[name] mutableCopy];
        if (j>=rows.count) return;
        rows[j]=row;
        self->lists[name]=rows;
        [self->lists writeToFile:supportPath(@"Playlists.plist") atomically:YES];
        dj_lib_add_local_file(open.URL.fileSystemRepresentation);
        publishCatalog(name,rows);
        [self refresh:nil];
    }];
}
- (void)loadDeck:(NSButton *)sender {
    int deck=(int)sender.tag;
    NSInteger i=table.selectedRow;
    if (i<0) {status.stringValue=@"Select a track first.";return;}
    NSDictionary *row=visible[i];
    if (!playablePath(row[@"path"])) {status.stringValue=@"Link a readable local audio file first.";return;}
    if (dj_deck_is_playing(deck)||dj_deck_is_loading(deck)) {status.stringValue=@"Deck busy. Stop playback or choose another deck."; return;}
    dj_deck_load_file(deck,[row[@"path"] fileSystemRepresentation],[row[@"title"] UTF8String],[row[@"artist"] UTF8String],"");
    status.stringValue=[NSString stringWithFormat:@"Sent %@ to deck %d.",row[@"title"],deck+1];
}
- (void)button:(NSString *)title action:(SEL)method x:(CGFloat)x y:(CGFloat)y w:(CGFloat)width tag:(int)tag {
    NSButton *b=[NSButton buttonWithTitle:title target:self action:method];
    b.frame=NSMakeRect(x,y,width,32);
    b.tag=tag;
    [panel.contentView addSubview:b];
}
- (instancetype)init {
    if (!(self=[super init])) return nil;
    panel=[[NSPanel alloc]initWithContentRect:NSMakeRect(0,0,760,475) styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable backing:NSBackingStoreBuffered defer:NO];
    panel.releasedWhenClosed=NO;
    panel.title=@"Sanguine · Playlists";
    [panel center];
    NSView *v=panel.contentView;
    NSTextField *heading=[NSTextField labelWithString:@"Match playlist exports to your music"];
    heading.font=[NSFont boldSystemFontOfSize:19];
    heading.frame=NSMakeRect(20,430,700,28);[v addSubview:heading];
    NSTextField *hint=[NSTextField labelWithString:@"Select songs in Music or import a CSV, Apple XML or M3U playlist. Playback uses local files."];
    hint.frame=NSMakeRect(20,405,725,22);[v addSubview:hint];
    selector=[[NSPopUpButton alloc]initWithFrame:NSMakeRect(16,359,305,32) pullsDown:NO];
    selector.target=self;selector.action=@selector(refresh:);[v addSubview:selector];
    [self button:@"Import playlist…" action:@selector(importList:) x:329 y:359 w:150 tag:0];
    search=[[NSSearchField alloc]initWithFrame:NSMakeRect(490,363,249,25)];
    search.target=self;search.action=@selector(refresh:);search.sendsSearchStringImmediately=YES;
    search.placeholderString=@"Search playlist";[v addSubview:search];
    NSScrollView *scroll=[[NSScrollView alloc]initWithFrame:NSMakeRect(20,94,720,254)];
    table=[[NSTableView alloc]initWithFrame:scroll.bounds];
    for (NSString *key in @[@"title",@"artist",@"path"]) {
        NSTableColumn *column=[[NSTableColumn alloc]initWithIdentifier:key];
        column.title=[key isEqual:@"path"]?@"Local file":key.capitalizedString;
        column.width=[key isEqual:@"title"]?345:[key isEqual:@"artist"]?210:120;
        [table addTableColumn:column];
    }
    table.rowHeight=25;table.delegate=self;table.dataSource=self;
    table.usesAlternatingRowBackgroundColors=YES;
    scroll.documentView=table;scroll.hasVerticalScroller=YES;[v addSubview:scroll];
    status=[NSTextField labelWithString:@""];
    status.frame=NSMakeRect(20,60,720,23);[v addSubview:status];
    [self button:@"Link local file…" action:@selector(linkFile:) x:14 y:16 w:150 tag:0];
    [self button:@"From Music" action:@selector(fromMusic:) x:170 y:16 w:125 tag:0];
    for (int i=0; i<4; i++)
        [self button:[NSString stringWithFormat:@"Load %d",i+1] action:@selector(loadDeck:) x:369+i*95 y:16 w:92 tag:i];
    lists=[NSMutableDictionary dictionaryWithContentsOfFile:supportPath(@"Playlists.plist")] ?: [NSMutableDictionary dictionary];
    for (NSString *name in lists.allKeys) {
        if ([lists[name] isKindOfClass:NSArray.class]) lists[name]=resolveSongs(lists[name]);
        else [lists removeObjectForKey:name];
    }
    [self selectList:nil];
    return self;
}
- (void)show { [panel makeKeyAndOrderFront:nil]; }
@end

void dj_show_catalog(void) {
    static PlaylistWindow *window;
    if (!window) window=[PlaylistWindow new];
    [window show];
}
