// Included from catalog.m test fixture. Never use a real network or user database.
static NSMutableDictionary *imported;
static _Atomic int responseCode;
static _Atomic int calls;

void dj_playlist_batch_begin(void) {}
int dj_playlist_batch_end(void) {return 1;}
void dj_playlist_import(NSString *source,NSString *name,NSArray *rows) {
    assert(NSThread.isMainThread && name.length && rows.count);
    imported[source]=rows;
}

@interface PlaylistProtocol : NSURLProtocol
@end
@implementation PlaylistProtocol
+ (BOOL)canInitWithRequest:(NSURLRequest *)request { return [request.URL.host isEqual:@"open.spotify.com"]; }
+ (NSURLRequest *)canonicalRequestForRequest:(NSURLRequest *)r { return r; }
- (void)stopLoading {}
- (void)startLoading {
    ++calls;
    NSString *body=@"<script type='application/json' id='__NEXT_DATA__'>{\"props\":{\"pageProps\":{\"state\":{\"data\":{\"entity\":{"
        "\"name\":\"Club\",\"trackList\":[{\"title\":\"A, B\",\"subtitle\":\"Example\",\"uri\":\"spotify:track:abc\",\"duration\":130500},"
        "{\"title\":\"Remote\",\"subtitle\":\"B\",\"uri\":\"spotify:track:def\"}]}}}}}}</script>";
    NSHTTPURLResponse *r=[[NSHTTPURLResponse alloc] initWithURL:self.request.URL statusCode:responseCode HTTPVersion:nil headerFields:nil];
    [self.client URLProtocol:self didReceiveResponse:r cacheStoragePolicy:NSURLCacheStorageNotAllowed];
    [self.client URLProtocol:self didLoadData:[body dataUsingEncoding:NSUTF8StringEncoding]];
    [self.client URLProtocolDidFinishLoading:self];
}
@end

static void waitSync(void) {
    NSDate *deadline=[NSDate dateWithTimeIntervalSinceNow:5];
    while (dj_spotify_syncing() && deadline.timeIntervalSinceNow>0)
        [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
    assert(!dj_spotify_syncing());
    assert(dj_spotify_done()==dj_spotify_total());
}

static void testSync(void) {
    imported=[NSMutableDictionary new];
    [NSURLProtocol registerClass:PlaylistProtocol.class];
    assert(!spotifyResource(@"https://example.invalid/playlist/ab"));
    assert([spotifyResource(@"spotify:track:abc") isEqual:@"track/abc"]);
    assert([spotifyResource(@"https://open.spotify.com/intl-de/album/ABC?si=secret") isEqual:@"album/ABC"]);
    assert([NSFileManager.defaultManager createDirectoryAtPath:savedURLFile().stringByDeletingLastPathComponent
        withIntermediateDirectories:YES attributes:nil error:nil]);
    assert([NSFileManager.defaultManager createDirectoryAtPath:syncDatabasePath(@"softtseek.db").stringByDeletingLastPathComponent
        withIntermediateDirectories:YES attributes:nil error:nil]);
    assert(([@{@"Previously saved":@[@{@"title":@"A, B",@"artist":@"Example"}]} writeToFile:supportPath(@"Playlists.plist") atomically:YES]));
    sqlite3 *db=NULL;
    assert(!sqlite3_open(syncDatabasePath(@"softtseek.db").fileSystemRepresentation,&db));
    assert(!sqlite3_exec(db,"CREATE TABLE spotify_sync_songs(artist,title,playlist_id,playlist_name,spotify_track_id);"
                         "INSERT INTO spotify_sync_songs VALUES ('Example','A, B','p1','First','abc');"
                         "INSERT INTO spotify_sync_songs VALUES ('Example','A, B','p2','Second','abc');"
                         "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<300) "
                         "INSERT INTO spotify_sync_songs SELECT 'Artist','Track '||i,'p2','Second','id'||i FROM n;"
                         "CREATE TABLE youtube_sync_songs(artist,title,playlist_id,playlist_name,youtube_video_id);"
                         "INSERT INTO youtube_sync_songs VALUES ('Channel','Title','videos','Live','AbcdefghiJ1');",NULL,NULL,NULL));
    sqlite3_close(db);
    assert(!sqlite3_open(syncDatabasePath(@"library.db").fileSystemRepresentation,&db));
    char *sql=sqlite3_mprintf("CREATE TABLE tracks(id,file_path,title,artist,album,genre,duration,bpm);"
                              "INSERT INTO tracks VALUES(1,%Q,'A, B','Example','LP','Techno',120,145);"
                              "CREATE TABLE playlists(id,name); INSERT INTO playlists VALUES('local','SoFTTSeek');"
                              "CREATE TABLE playlist_tracks(playlist_id,track_id,position);"
                              "INSERT INTO playlist_tracks VALUES('local',1,1);",file.UTF8String);
    assert(!sqlite3_exec(db,sql,NULL,NULL,NULL));
    sqlite3_free(sql);
    sqlite3_close(db);

    dj_spotify_start();
    waitSync();
    assert([imported[@"catalog:Previously saved"][0][@"path"] isEqual:file]);
    assert(imported.count==5 && dj_spotify_failed()==0 && dj_spotify_total()==304);
    assert([imported[@"softtseek:local"][0][@"path"] isEqual:file]);
    assert([imported[@"youtube:playlist:videos"][0][@"uri"] isEqual:@"https://www.youtube.com/watch?v=AbcdefghiJ1"]);
    assert([imported[@"spotify:playlist:p2"] count]==301 && dj_spotify_count()==302);
    assert(dj_spotify_bpm(0)==126 && dj_spotify_bpm(1)==126 && dj_spotify_bpm(2)==0);
    assert(![spotifyRow(2)[@"key"] length]);
    uint8_t buffer[64]={0};
    assert(dj_spotify_key(0,buffer,sizeof buffer)==2 && !memcmp(buffer,"9B",2));
    assert(dj_spotify_genre(0,buffer,sizeof buffer)==6 && !memcmp(buffer,"Techno",6));
    assert(dj_spotify_list(1,buffer,sizeof buffer)==6 && !memcmp(buffer,"Second",6));
    assert(!dj_spotify_title(-1,buffer,sizeof buffer));
    assert(!dj_spotify_artist(10000,buffer,sizeof buffer));

    responseCode=503;
    dj_spotify_sync("https://open.spotify.com/playlist/z?si=no-cache");
    waitSync();
    assert(dj_spotify_failed()==1 && dj_spotify_count()==302 && calls==1);
    responseCode=200;
    dj_spotify_retry();
    waitSync();
    assert(calls==2 && dj_spotify_failed()==0 && dj_spotify_total()==306 && dj_spotify_count()==304);
    assert([imported[@"spotify:playlist:z"] count]==2 && dj_spotify_dur(0)==130.5f);
    assert([spotifyRow(0)[@"list"] isEqual:@"Club"] && dj_spotify_bpm(0)==126);
    assert([spotifyRow(1)[@"title"] isEqual:@"Remote"] && dj_spotify_bpm(1)==0);
    assert([[NSString stringWithContentsOfFile:savedURLFile() encoding:NSUTF8StringEncoding error:nil]
        isEqual:@"https://open.spotify.com/playlist/z"]);
    uint64_t previous=dj_spotify_gen();
    localBPM=132;
    dj_spotify_library_changed();
    NSDate *deadline=[NSDate dateWithTimeIntervalSinceNow:3];
    while (dj_spotify_gen()==previous && deadline.timeIntervalSinceNow>0)
        [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
    assert(dj_spotify_gen()>previous && dj_spotify_bpm(0)==132 && [spotifyRow(0)[@"list"] isEqual:@"Club"]);
    assert([imported[@"spotify:playlist:p1"][0][@"bpm"] intValue]==132);
    puts("PASS Spotify / SoFTTSeek sync, migration, large/mixed playlists, measured metadata, progress, failure and retry");
}
