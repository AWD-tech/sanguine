// Included once by catalog.m. Only the main thread publishes and reads the
// displayed rows. Discovery, SQLite reads and local matching run off-thread.
#import <sqlite3.h>
#import <stdatomic.h>
extern void dj_load_spotify_saved(int32_t deck,const char *title,const char *artist);

static NSArray *spotifyRows;
static NSDictionary *publishedLists;
static NSString *syncStatus, *syncName, *lastRequest, *primarySource;
static uint64_t syncRevision;
static BOOL syncing;
static _Atomic int syncDone, syncTotal, syncFailed;
static _Atomic bool refreshScheduled;
static NSDictionary *rawLists, *folderTags; // Only touched by syncQueue.

static dispatch_queue_t syncQueue(void) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ q=dispatch_queue_create("dev.blood.sanguine.playlist-sync",DISPATCH_QUEUE_SERIAL); });
    return q;
}

static NSString *syncDatabasePath(NSString *name) {
    return [@(getenv("HOME")) stringByAppendingPathComponent:
        [@"Library/Application Support/SoFTTSeek" stringByAppendingPathComponent:name]];
}

// No table writes, even when SoFTTSeek is closed. Older installs may lack
// one of the provider tables or the playlist_name/playlist_id columns.
static sqlite3 *syncOpen(NSString *name) {
    NSString *path=syncDatabasePath(name);
    if (![NSFileManager.defaultManager fileExistsAtPath:path]) return NULL;
    sqlite3 *db=NULL;
    int rc=sqlite3_open_v2(path.fileSystemRepresentation,&db,SQLITE_OPEN_READONLY,NULL);
    if (rc!=SQLITE_OK) { sqlite3_close(db); ++syncFailed; return NULL; }
    sqlite3_busy_timeout(db,800);
    return db;
}

static void syncQuery(sqlite3 *db, const char *sql, void (^read)(NSDictionary *)) {
    sqlite3_stmt *stmt=NULL;
    int rc=sqlite3_prepare_v2(db,sql,-1,&stmt,NULL);
    if (rc==SQLITE_OK) {
        NSMutableArray *fields=[NSMutableArray new];
        for (int i=0;i<sqlite3_column_count(stmt);i++) [fields addObject:@(sqlite3_column_name(stmt,i))];
        while ((rc=sqlite3_step(stmt))==SQLITE_ROW) @autoreleasepool {
            NSMutableDictionary *values=[NSMutableDictionary new];
            for (int i=0;i<(int)fields.count;i++) {
                const unsigned char *s=sqlite3_column_text(stmt,i);
                if (s) values[fields[i]]=[NSString stringWithUTF8String:(const char *)s] ?: @"";
            }
            read(values);
        }
    }
    if (rc!=SQLITE_DONE) ++syncFailed;
    sqlite3_finalize(stmt);
}

static BOOL hasSyncTable(sqlite3 *db,const char *name) {
    return sqlite3_table_column_metadata(db,NULL,name,NULL,NULL,NULL,NULL,NULL,NULL)==SQLITE_OK;
}

static void addSynced(NSMutableDictionary *lists, NSString *source, NSString *name, NSDictionary *row) {
    if (!lists[source]) lists[source]=[NSMutableArray new];
    NSMutableDictionary *track=row.mutableCopy;
    track[@"list"]=name;
    [lists[source] addObject:track];
}

static NSString *readSoFTTSeek(NSMutableDictionary *lists, NSMutableDictionary *tags) {
    sqlite3 *db=syncOpen(@"softtseek.db");
    __block NSString *url=@"";
    if (db) {
        if (hasSyncTable(db,"spotify_sync_settings"))
            syncQuery(db,"SELECT playlist_url FROM spotify_sync_settings WHERE enabled=1 ORDER BY id DESC LIMIT 1",
                ^(NSDictionary *v) { url=clean(v[@"playlist_url"]); });
        for (int k=0;k<2;k++) {
            BOOL spotify=k==0;
            if (!hasSyncTable(db,spotify?"spotify_sync_songs":"youtube_sync_songs")) continue;
            syncQuery(db,spotify?"SELECT * FROM spotify_sync_songs ORDER BY rowid":"SELECT * FROM youtube_sync_songs ORDER BY rowid",
                ^(NSDictionary *v) {
                    NSString *name=clean(v[@"playlist_name"]);
                    if (!name.length) name=spotify ? @"SoFTTSeek Spotify" : @"SoFTTSeek YouTube";
                    NSString *pid=clean(v[@"playlist_id"]);
                    NSString *source=[(spotify?@"spotify:playlist:":@"youtube:playlist:") stringByAppendingString:pid.length?pid:name];
                    NSString *tid=clean(v[spotify?@"spotify_track_id":@"youtube_video_id"]);
                    NSMutableDictionary *song=[@{@"title":clean(v[@"title"]),@"artist":clean(v[@"artist"]),
                        @"album":clean(v[@"album"]),@"path":clean(v[@"local_path"]),
                        @"duration":@([v[@"duration_ms"] doubleValue]/1000.),@"kind":spotify?@2:@3} mutableCopy];
                    if (spotify && tid.length) song[@"uri"]=[@"spotify:track:" stringByAppendingString:tid];
                    if (!spotify && validVideoID(tid)) {
                        song[@"uri"]=[@"https://www.youtube.com/watch?v=" stringByAppendingString:tid];
                        song[@"id"]=tid;
                        song[@"kind"]=@1;
                    }
                    addSynced(lists,source,name,song);
                });
        }
        sqlite3_close(db);
    }
    db=syncOpen(@"library.db");
    if (db) {
        if (hasSyncTable(db,"tracks")) {
            syncQuery(db,"SELECT id,file_path,title,artist,album,genre,duration,bpm FROM tracks",^(NSDictionary *v){
                NSString *path=clean(v[@"file_path"]);
                if (path.length) tags[path]=@{@"title":clean(v[@"title"]),@"artist":clean(v[@"artist"]),@"path":path,
                    @"genre":clean(v[@"genre"]),@"album":clean(v[@"album"]),@"duration":@([v[@"duration"] doubleValue]),
                    @"bpm":@([v[@"bpm"] doubleValue]),@"kind":@0};
            });
            if (hasSyncTable(db,"playlist_tracks") && hasSyncTable(db,"playlists"))
                syncQuery(db,"SELECT p.id,p.name,t.file_path FROM playlists p JOIN playlist_tracks pt ON pt.playlist_id=p.id "
                          "JOIN tracks t ON t.id=pt.track_id ORDER BY p.id,pt.position",^(NSDictionary *v){
                    NSDictionary *track=tags[clean(v[@"file_path"])];
                    NSString *name=clean(v[@"name"]);
                    if (track && name.length) addSynced(lists,[@"softtseek:" stringByAppendingString:v[@"id"]],name,track);
                });
        }
        sqlite3_close(db);
    }
    return url;
}

static NSString *spotifyResource(NSString *input) {
    static NSRegularExpression *rx;
    static dispatch_once_t once;
    dispatch_once(&once, ^{rx=[NSRegularExpression regularExpressionWithPattern:
        @"^(?:https://open\\.spotify\\.com/(?:intl-[a-zA-Z-]+/|embed/)?|spotify:)(playlist|album|track)[/:]([A-Za-z0-9]{1,64})/?(?:[?#].*)?$"
        options:0 error:nil]; });
    NSTextCheckingResult *m=[rx firstMatchInString:input options:0 range:NSMakeRange(0,input.length)];
    if (!m) return nil;
    return [NSString stringWithFormat:@"%@/%@",[input substringWithRange:[m rangeAtIndex:1]],[input substringWithRange:[m rangeAtIndex:2]]];
}

static NSDictionary *syncObject(id value) {
    return [value isKindOfClass:NSDictionary.class] ? value : nil;
}

static NSArray *parseSpotifyPage(NSData *body, NSString **name) {
    NSString *html=[[NSString alloc] initWithData:body encoding:NSUTF8StringEncoding];
    if (!html.length) return nil;
    NSRange script=[html rangeOfString:@"<script[^>]*\\bid=['\"]__NEXT_DATA__['\"][^>]*>" options:NSRegularExpressionSearch];
    if (script.location==NSNotFound) return nil;
    NSUInteger start=NSMaxRange(script);
    NSRange end=[html rangeOfString:@"</script>" options:0 range:NSMakeRange(start,html.length-start)];
    if (end.location==NSNotFound) return nil;
    NSData *blob=[[html substringWithRange:NSMakeRange(start,end.location-start)] dataUsingEncoding:NSUTF8StringEncoding];
    NSDictionary *entity=syncObject([NSJSONSerialization JSONObjectWithData:blob options:0 error:nil]);
    for (NSString *field in @[@"props",@"pageProps",@"state",@"data",@"entity"]) entity=syncObject(entity[field]);
    if (!entity) return nil;
    NSString *title=clean(entity[@"name"]);
    if (title.length) *name=title;
    id tracks=entity[@"trackList"];
    if ([entity[@"type"] isEqual:@"track"]) tracks=@[entity];
    if (![tracks isKindOfClass:NSArray.class]) return nil;
    NSMutableArray *result=[NSMutableArray new];
    for (id raw in tracks) @autoreleasepool {
        NSDictionary *track=syncObject(raw);
        NSString *artist=clean(track[@"subtitle"]);
        if (!artist.length && [track[@"artists"] isKindOfClass:NSArray.class]) {
            NSMutableArray *names=[NSMutableArray new];
            for (id a in track[@"artists"]) {
                NSString *n=clean(syncObject(a)[@"name"]);
                if (n.length) [names addObject:n];
            }
            artist=[names componentsJoinedByString:@", "];
        }
        NSString *trackTitle=clean(track[@"title"]);
        if (!trackTitle.length) trackTitle=clean(track[@"name"]);
        id ms=track[@"duration"];
        double duration=[ms respondsToSelector:@selector(doubleValue)] ? [ms doubleValue]/1000. : 0;
        NSString *album=clean(syncObject(track[@"album"])[@"name"]);
        if (!album.length && [entity[@"type"] isEqual:@"album"]) album=title;
        [result addObject:@{@"title":trackTitle,@"artist":artist,@"album":album,@"uri":clean(track[@"uri"]),
                            @"duration":@(duration),@"kind":@2}];
    }
    return result;
}

// Fetch public listing metadata only. Never issue requests to a pasted host.
static NSArray *spotifyPage(NSString *resource, NSString **name) {
    NSURL *url=[NSURL URLWithString:[@"https://open.spotify.com/embed/" stringByAppendingString:resource]];
    NSMutableURLRequest *req=[NSMutableURLRequest requestWithURL:url cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:10];
    [req setValue:@"Mozilla/5.0" forHTTPHeaderField:@"User-Agent"];
    dispatch_semaphore_t done=dispatch_semaphore_create(0);
    __block NSData *body;
    NSURLSessionDataTask *task=[NSURLSession.sharedSession dataTaskWithRequest:req completionHandler:^(NSData *data,NSURLResponse *r,NSError *error) {
        if (!error && [(NSHTTPURLResponse *)r statusCode]==200) body=data;
        dispatch_semaphore_signal(done);
    }];
    [task resume];
    if (dispatch_semaphore_wait(done,dispatch_time(DISPATCH_TIME_NOW,12*NSEC_PER_SEC))) { [task cancel]; return nil; }
    return body.length ? parseSpotifyPage(body,name) : nil;
}

static void indexTrack(NSMutableDictionary *paths, NSString *artist, NSString *title, NSString *path) {
    if (!artist.length || !title.length || !path.length) return;
    NSString *identifier=matchKey(artist,title);
    if (!paths[identifier]) paths[identifier]=path;
    else if (![paths[identifier] isEqual:path]) paths[identifier]=@""; // Ambiguous match.
}

static NSDictionary *resolveSynced(BOOL progress) {
    NSMutableDictionary *paths=[NSMutableDictionary new], *metadata=folderTags.mutableCopy ?: [NSMutableDictionary new];
    for (NSString *path in folderTags) {
        NSDictionary *v=folderTags[path];
        indexTrack(paths,v[@"artist"],v[@"title"],path);
    }
    NSMutableSet *indexed=[NSMutableSet new];
    LibraryTrack *library=calloc(4096,sizeof *library);
    int count=library ? dj_library_snapshot(library,4096) : 0;
    for (int i=0;i<count;i++) @autoreleasepool {
        LibraryTrack *e=library+i;
        NSString *path=@(e->path);
        if (!path.length) continue;
        [indexed addObject:path];
        indexTrack(paths,@(e->artist),@(e->title),path);
        NSMutableDictionary *values=[metadata[path] mutableCopy] ?: [NSMutableDictionary new];
        if (e->bpm>20 && e->bpm<=400) values[@"bpm"]=@(e->bpm);
        if (e->key>=1 && e->key<=12) values[@"key"]=[NSString stringWithFormat:@"%d%@",e->key,e->major?@"B":@"A"];
        if (e->genre[0] && ![values[@"genre"] length]) values[@"genre"]=@(e->genre) ?: @"";
        metadata[path]=values;
    }
    free(library);
    NSMutableDictionary *lists=[NSMutableDictionary new];
    for (NSString *source in rawLists) {
        NSMutableArray *songs=[NSMutableArray new];
        for (NSDictionary *v in rawLists[source]) @autoreleasepool {
            NSMutableDictionary *song=v.mutableCopy;
            NSString *path=clean(v[@"path"]);
            if (!playablePath(path)) {
                // Some filename-only records use "Title - Artist". Never choose an
                // ambiguous match or guess from a title substring.
                path=nil;
                if ([v[@"artist"] length] && [v[@"title"] length]) {
                    path=paths[matchKey(v[@"artist"],v[@"title"])] ?: paths[matchKey(v[@"title"],v[@"artist"])];
                }
                if (!playablePath(path)) path=@"";
            }
            song[@"path"]=path;
            if (progress && path.length && ![indexed containsObject:path] &&
                [path lengthOfBytesUsingEncoding:NSUTF8StringEncoding]<DJ_STR_PATH) {
                // Explicit SoFTTSeek paths can be outside every watched folder.
                [indexed addObject:path];
                dj_lib_add_local_file(path.fileSystemRepresentation);
            }
            NSDictionary *local=metadata[path];
            for (NSString *key in @[@"genre",@"album",@"key"])
                if ([local[key] length]) song[key]=local[key];
            if ([local[@"bpm"] doubleValue]>20 && [local[@"bpm"] doubleValue]<=400) song[@"bpm"]=local[@"bpm"];
            if (![song[@"duration"] doubleValue] && [local[@"duration"] doubleValue]>0) song[@"duration"]=local[@"duration"];
            if (![song[@"title"] length] && path.length) song[@"title"]=path.lastPathComponent.stringByDeletingPathExtension;
            if (![song[@"title"] length]) {
                if (progress) ++syncFailed;
            } else {
                if (![song[@"kind"] intValue] && !path.length) song[@"kind"]=@3;
                [songs addObject:song];
            }
            if (progress) ++syncDone;
        }
        if (songs.count) lists[source]=songs;
    }
    return lists;
}

extern void dj_playlist_batch_begin(void);
extern int dj_playlist_batch_end(void);
static void publishSynced(NSDictionary *lists, BOOL completed, NSString *message, NSString *primary) {
    if (!completed && [publishedLists isEqual:lists]) return;
    if (completed) primarySource=primary;
    NSMutableArray *tracks=[NSMutableArray new];
    NSArray *keys=[lists.allKeys sortedArrayUsingSelector:@selector(compare:)];
    dj_playlist_batch_begin();
    for (NSString *key in keys) {
        NSArray *items=lists[key];
        NSString *name=items.firstObject[@"list"];
        if (completed || ![publishedLists[key] isEqual:items])
            dj_playlist_import(key,name,items);
        if ([key hasPrefix:@"spotify:"]) {
            if ([key isEqual:primarySource]) [tracks insertObjects:items atIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0,items.count)]];
            else [tracks addObjectsFromArray:items];
        }
    }
    if (!dj_playlist_batch_end()) {
        syncFailed++;
        syncing=NO;
        syncStatus=@"Couldn’t save playlists. Check storage and retry.";
        ++syncRevision;
        return;
    }
    publishedLists=lists;
    // The Blood browser reserves IDs 20000…99999 for this aggregate view.
    // The individual playlists above retain every row.
    spotifyRows=tracks.count>80000 ? [tracks subarrayWithRange:NSMakeRange(0,80000)] : tracks;
    syncName=tracks.firstObject[@"list"] ?: @"Spotify Sync";
    if (completed) {
        syncing=NO;
        syncStatus=message;
    }
    ++syncRevision;
}

void dj_spotify_library_changed(void) {
    // Coalesce whole-library analysis bursts without taking a lock in the scanner.
    if (atomic_exchange(&refreshScheduled,true)) return;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,NSEC_PER_SEC/2),syncQueue(), ^{ @autoreleasepool {
        atomic_store(&refreshScheduled,false);
        if (!rawLists.count) return;
        NSDictionary *lists=resolveSynced(NO);
        dispatch_async(dispatch_get_main_queue(), ^{ publishSynced(lists,NO,nil,nil); });
    }});
}

static NSString *savedURLFile(void) {
    return [@(getenv("HOME")) stringByAppendingPathComponent:@".cache/blood-dj/spotify_url.txt"];
}

static void startPlaylistSync(NSString *requested, BOOL startup) {
    if (syncing) return;
    syncing=YES;
    syncDone=syncTotal=syncFailed=0;
    syncStatus=@"Reading playlists…";
    lastRequest=requested;
    dispatch_async(syncQueue(), ^{ @autoreleasepool {
        if (startup && ![NSFileManager.defaultManager fileExistsAtPath:supportPath(@"CatalogImported.v1")]) {
            NSDictionary *saved=[NSDictionary dictionaryWithContentsOfFile:supportPath(@"Playlists.plist")];
            NSMutableDictionary *migration=[NSMutableDictionary new];
            for (NSString *name in saved) if ([saved[name] isKindOfClass:NSArray.class]) {
                NSArray *rows=resolveSongs(saved[name]);
                if (rows.count) migration[name]=rows;
            }
            dispatch_async(dispatch_get_main_queue(), ^{
                for (NSString *name in migration) publishCatalog(name,migration[name]);
                // Do not resurrect collections deleted by the user after migration.
                // Leave the marker absent if the destination could not be written.
                NSDictionary *collections=[NSDictionary dictionaryWithContentsOfFile:supportPath(@"Collections.plist")];
                NSMutableSet *sources=[NSMutableSet new];
                if ([collections[@"lists"] isKindOfClass:NSArray.class])
                    for (id list in collections[@"lists"]) if (syncObject(list)[@"source"]) [sources addObject:list[@"source"]];
                for (NSString *name in migration) if (![sources containsObject:[@"catalog:" stringByAppendingString:name]]) return;
                [NSData.data writeToFile:supportPath(@"CatalogImported.v1") atomically:YES];
            });
        }
        NSMutableDictionary *sourceLists=[NSMutableDictionary new], *tags=[NSMutableDictionary new];
        NSString *configured=readSoFTTSeek(sourceLists,tags);
        NSString *url=requested.length?requested:configured;
        NSString *primary=nil;
        NSString *error=nil;
        if (url.length) {
            NSString *resource=spotifyResource(url);
            NSString *title=@"Spotify Sync";
            NSArray *page=resource ? spotifyPage(resource,&title) : nil;
            if (page.count) {
                primary=[@"spotify:" stringByAppendingString:[resource stringByReplacingOccurrencesOfString:@"/" withString:@":"]];
                // Keep exact local file associations from the database, in web playlist order.
                NSMutableDictionary *matched=[NSMutableDictionary new];
                NSArray *dbTracks=sourceLists[primary];
                for (NSDictionary *v in dbTracks) if ([v[@"uri"] length]) matched[v[@"uri"]]=v;
                [sourceLists removeObjectForKey:primary];
                for (NSDictionary *track in page) {
                    NSMutableDictionary *song=track.mutableCopy;
                    NSDictionary *prior=matched[track[@"uri"]];
                    [matched removeObjectForKey:track[@"uri"]];
                    if ([prior[@"path"] length]) song[@"path"]=prior[@"path"];
                    if (![song[@"album"] length] && [prior[@"album"] length]) song[@"album"]=prior[@"album"];
                    addSynced(sourceLists,primary,title,song);
                }
                // Public previews may provide only a prefix of a larger synced list.
                for (NSDictionary *v in dbTracks) if (![v[@"uri"] length] || matched[v[@"uri"]])
                    addSynced(sourceLists,primary,title,v);
                if (requested.length) {
                    NSString *canonical=[@"https://open.spotify.com/" stringByAppendingString:resource];
                    [canonical writeToFile:savedURLFile() atomically:YES encoding:NSUTF8StringEncoding error:nil];
                }
            } else {
                ++syncFailed;
                error=resource ? @"Couldn’t read Spotify playlist. Check access and retry." : @"Enter a Spotify playlist, album or track URL.";
            }
        }
        if (syncFailed && rawLists.count) {
            // Keep the last complete snapshot on transport or database errors.
            dispatch_async(dispatch_get_main_queue(), ^{
                syncing=NO;
                syncStatus=error ?: @"Couldn’t read SoFTTSeek. Retry sync.";
                ++syncRevision;
            });
            return;
        }
        rawLists=sourceLists;
        folderTags=tags;
        int total=0;
        for (NSArray *tracks in sourceLists.allValues) total+=(int)tracks.count;
        syncTotal=total;
        int before=syncFailed;
        NSDictionary *resolved=resolveSynced(YES);
        int imported=syncDone-(syncFailed-before);
        NSString *status=error ?: (before ? @"Couldn’t read SoFTTSeek. Retry sync." :
            (!total ? @"Paste a Spotify URL or sync playlists in SoFTTSeek." :
            [NSString stringWithFormat:@"%d tracks synced · %lu playlists",imported,resolved.count]));
        dispatch_async(dispatch_get_main_queue(), ^{ publishSynced(resolved,YES,status,primary); });
    }});
}

void dj_spotify_start(void) {
    NSString *last=clean([NSString stringWithContentsOfFile:savedURLFile() encoding:NSUTF8StringEncoding error:nil]);
    startPlaylistSync(spotifyResource(last) ? last : @"",YES);
}
void dj_spotify_sync(const char *url) { startPlaylistSync(url?clean(@(url)):@"",NO); }
void dj_spotify_retry(void) { startPlaylistSync(lastRequest ?: @"",NO); }
int32_t dj_spotify_done(void) { return syncDone; }
int32_t dj_spotify_total(void) { return syncTotal; }
int32_t dj_spotify_failed(void) { return syncFailed; }
int32_t dj_spotify_count(void) { return (int32_t)spotifyRows.count; }
uint64_t dj_spotify_gen(void) { return syncRevision; }
int32_t dj_spotify_syncing(void) { return syncing; }

static NSDictionary *spotifyRow(int32_t i) {
    return (NSUInteger)i<spotifyRows.count ? spotifyRows[i] : nil;
}
static uint64_t spotifyText(NSString *s,uint8_t *dst,size_t cap) {
    if (!dst || !cap || !s.length) return 0;
    NSUInteger used=0;
    [s getBytes:dst maxLength:cap usedLength:&used encoding:NSUTF8StringEncoding options:0
          range:NSMakeRange(0,s.length) remainingRange:NULL];
    return used;
}
float dj_spotify_bpm(int32_t i) { return [spotifyRow(i)[@"bpm"] floatValue]; }
float dj_spotify_dur(int32_t i) { return [spotifyRow(i)[@"duration"] floatValue]; }
uint64_t dj_spotify_title(int32_t i,uint8_t *dst,size_t cap) { return spotifyText(spotifyRow(i)[@"title"],dst,cap); }
uint64_t dj_spotify_artist(int32_t i,uint8_t *dst,size_t cap) { return spotifyText(spotifyRow(i)[@"artist"],dst,cap); }
uint64_t dj_spotify_album(int32_t i,uint8_t *dst,size_t cap) { return spotifyText(spotifyRow(i)[@"album"],dst,cap); }
uint64_t dj_spotify_uri(int32_t i,uint8_t *dst,size_t cap) { return spotifyText(spotifyRow(i)[@"uri"],dst,cap); }
uint64_t dj_spotify_local_path(int32_t i,uint8_t *dst,size_t cap) { return spotifyText(spotifyRow(i)[@"path"],dst,cap); }
uint64_t dj_spotify_list(int32_t i,uint8_t *dst,size_t cap) { return spotifyText(spotifyRow(i)[@"list"],dst,cap); }
uint64_t dj_spotify_key(int32_t i,uint8_t *dst,size_t cap) { return spotifyText(spotifyRow(i)[@"key"],dst,cap); }
uint64_t dj_spotify_genre(int32_t i,uint8_t *dst,size_t cap) { return spotifyText(spotifyRow(i)[@"genre"],dst,cap); }
uint64_t dj_spotify_status(uint8_t *dst,size_t cap) { return spotifyText(syncStatus,dst,cap); }
uint64_t dj_spotify_playlist_name(uint8_t *dst,size_t cap) { return spotifyText(syncName,dst,cap); }

void dj_deck_load_spotify(int32_t deck,int32_t i) {
    NSDictionary *item=spotifyRow(i);
    if (!item || deck<0 || deck>=4) return;
    if (playablePath(item[@"path"]))
        dj_deck_load_file(deck,[item[@"path"] fileSystemRepresentation],[item[@"title"] UTF8String],
                          [item[@"artist"] UTF8String],[item[@"genre"] UTF8String] ?: "");
    else dj_load_spotify_saved(deck,[item[@"title"] UTF8String],[item[@"artist"] UTF8String]);
}
