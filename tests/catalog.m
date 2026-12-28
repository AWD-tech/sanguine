// Offline playlist matching and sampler restoration in a temporary home.
#import "../csrc/catalog.m"
#import <assert.h>
static NSString *file;
static int localBPM=126;
void dj_load_spotify_saved(int deck,const char *title,const char *artist) { abort(); }
static int assigned=-1, remote=-1;
void dj_assign_local(int i,const char *path,const char *name) { assigned=i; assert([file isEqual:@(path)]); }
void dj_restore_remote_pad(int i,const char *path,const char *name) { remote=i; }
void dj_deck_load_file(int d,const char *p,const char *t,const char *a,const char *g) { abort(); }
void dj_lib_add_local_file(const char *p) { abort(); }
int dj_deck_is_playing(int d) { return 0; }
int dj_deck_is_loading(int d) { return 0; }
int dj_library_snapshot(LibraryTrack *items,int capacity) {
    assert(capacity>0);
    items->bpm=localBPM;
    items->key=9;
    items->major=1;
    strcpy(items->title,"A, B");
    strcpy(items->artist,"Example");
    strcpy(items->path,file.UTF8String);
    return 1;
}
#import "sync.m"
int main(void) { @autoreleasepool {
    NSString *folder=@(getenv("HOME"));
    file=[folder stringByAppendingPathComponent:@"music.wav"];
    assert([NSData.data writeToFile:file atomically:YES]);
    NSURL *url=[NSURL fileURLWithPath:[folder stringByAppendingPathComponent:@"list.csv"]];
    NSString *body=@"Track Name,Artist Name(s),Track URI\r\n\"A, B\",Example,spotify:track:one\r\nAnother,Other,https://example.invalid/song.mp3\r\n";
    assert([body writeToURL:url atomically:YES encoding:NSUTF8StringEncoding error:nil]);
    NSArray *rows=resolveSongs(readPlaylist(url));
    assert(rows.count==2 && [rows[0][@"path"] isEqual:file] && ![rows[1][@"path"] length]);
    assert([rows[0][@"uri"] isEqual:@"spotify:track:one"] && [rows[0][@"kind"] intValue]==2);
    body=@"Track Name,Artist Name(s),Track URI,Tempo,Key,Mode,Duration (ms),Genres\nFirst,A,spotify:track:one,134,0,1,123000,House\nNext,B,spotify:track:two,101,9,0,121000,Pop";
    assert([body writeToURL:url atomically:YES encoding:NSUTF8StringEncoding error:nil]);
    rows=resolveSongs(readPlaylist(url));
    assert([rows[0][@"bpm"] intValue]==134 && [rows[0][@"key"] isEqual:@"8B"] && [rows[1][@"key"] isEqual:@"8A"]);
    assert([rows[0][@"duration"] intValue]==123 && [rows[1][@"genre"] isEqual:@"Pop"]);
    url=[NSURL fileURLWithPath:[folder stringByAppendingPathComponent:@"list.m3u8"]];
    assert([@"#EXTM3U\n#EXTINF:1,Tester - Song\nmusic.wav\nhttps://example.invalid/audio.mp3" writeToURL:url atomically:YES encoding:NSUTF8StringEncoding error:nil]);
    rows=readPlaylist(url);
    assert(rows.count==1 && [rows[0][@"artist"] isEqual:@"Tester"] && [rows[0][@"path"] isEqual:file]);
    url=[NSURL fileURLWithPath:[folder stringByAppendingPathComponent:@"list.xml"]];
    NSDictionary *xml=@{@"Tracks":@{@"1":@{@"Name":@"One",@"Location":[NSURL fileURLWithPath:file].absoluteString},
                                     @"2":@{@"Name":@"Two"}},@"Playlists":@[@{@"Playlist Items":@[@{@"Track ID":@2},@{@"Track ID":@1}]}]};
    assert([xml writeToURL:url atomically:YES]);
    rows=readPlaylist(url);
    assert(rows.count==2 && [rows[0][@"title"] isEqual:@"Two"] && [rows[1][@"path"] isEqual:file]);
    dj_save_sample(31,3,file.UTF8String,"Local pad");
    dj_save_sample(31,2,"/missing.wav","Stale");
    dj_save_sample(16,1,"https://www.myinstants.com/media/sounds/test.mp3","Remote pad");
    dj_save_sample(15,1,"https://example.invalid/not-a-sound.mp3","Unknown host");
    dj_restore_banks();
    assert(assigned==31 && remote==16);
    testSync();
    puts("PASS CSV, M3U8, Music XML, local matching and sampler bank persistence");
} }
