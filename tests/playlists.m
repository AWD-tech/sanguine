#import "../csrc/playlists.m"
void dj_browse_track(NSDictionary *row) { abort(); }
void dj_open_mix(void) { abort(); }
int dj_mix_enqueue(const char *path,const char *title,const char *artist,const char *genre) { abort(); }
#import <assert.h>
void dj_lib_add_local_file(const char *p) { abort(); }
void dj_edit_tempo(const char *p) { abort(); }
void dj_reanalyze_path(const char *p) { abort(); }
int dj_stem_prepare_path(const char *p) { abort(); }
int main(void) { @autoreleasepool {
    assert([sgKeyLabel(@"8B",1) isEqual:@"Cmaj"]);
    assert([sgKeyLabel(@"3A",1) isEqual:@"Bbmin"]);
    assert([sgKeyLabel(@"8B",2) isEqual:@"1d"]);
    assert([sgKeyLabel(@"",1) isEqual:@"—"]);
    for (int n=1;n<=12;n++) for (NSString *mode in @[@"A",@"B"]) {
        NSString *raw=[NSString stringWithFormat:@"%d%@",n,mode];
        assert([sgKeyLabel(raw,0) isEqual:raw]);
        assert([sgKeyLabel(raw,1) hasSuffix:[mode isEqual:@"A"]?@"min":@"maj"]);
    }
    assert(dj_lists_count()==0);
    dj_playlist_import(@"spotify:one",@"Friday",@[@{@"title":@"One",@"kind":@2,@"uri":@"spotify:track:1"}]);
    assert(dj_lists_count()==1 && dj_list_size(0)==1);
    dj_rows_begin();
    dj_rows_add(0,-1,"","/some/track","","","Local","Example","House","8A",120,60);
    dj_rows_add(1,-1,"","","https://www.youtube.com/watch?v=abcdefghijk","abcdefghijk","Video","Channel","","",0,0);
    assert(dj_list_drop(0,-1));
    assert(dj_list_size(0)==3);
    updateAttrs(@{@"color":@4});
    // Sync after a user edit must preserve their local copy.
    dj_playlist_import(@"spotify:one",@"Friday",@[@{@"title":@"Two",@"kind":@2,@"uri":@"spotify:track:2"}]);
    assert(dj_lists_count()==2 && dj_list_size(0)==3 && dj_list_size(1)==1);
    assert([lists[1][@"name"] isEqual:@"Friday (2)"]);
    dj_rows_begin();
    dj_rows_add(0,1,"","/some/track","","","Local","Example","House","8A",120,60);
    dj_rows_add(1,2,"","","https://www.youtube.com/watch?v=abcdefghijk","abcdefghijk","Video","Channel","","",0,0);
    assert(dj_list_drop(0,0));
    assert(!dj_list_remove(0)); // stale ordinals
    lists=nil; edits=nil;
    assert(dj_lists_count()==2 && dj_list_row(0,0)==0 && dj_row_value(0)==120);
    assert(dj_track_attrs("/some/track")==5);
    assert(dj_list_row(0,1)==1 && [record[@"id"] isEqual:@"abcdefghijk"]);
    assert(dj_list_row(0,2)==2 && [record[@"uri"] isEqual:@"spotify:track:1"]);
    dj_rows_begin();
    dj_rows_add(0,0,"","/some/track","","","Local","Example","House","8A",120,60);
    assert(dj_list_remove(0) && dj_list_size(0)==2);
    assert(dj_list_row(0,0)==1);
    assert(!dj_list_drop(2,0));
    uint64_t old=dj_lists_gen();
    dj_playlist_batch_begin();
    dj_playlist_import(@"db:1",@"One",@[@{@"title":@"Item"}]);
    dj_playlist_import(@"db:2",@"Two",@[@{@"title":@"Item"}]);
    assert(dj_playlist_batch_end() && dj_lists_gen()==old+1 && dj_lists_count()==4);
    assert(parseBPM(@"122,25")==122.25 && parseBPM(@"  ")==0);
    assert(parseBPM(@"41")==41 && parseBPM(@"400")==400);
    for (NSString *bad in @[@"0",@"40",@"401",@"1e2",@"nan",@"123 BPM",@"122.2.2",@"99.124"])
        assert(parseBPM(bad)<0);
    NSString *uri=@"spotify:track:one";
    NSString *identifier=mixID(uri,uri);
    assert(saveMix(identifier,122.25,@"3B")==9);
    dj_playlist_import(@"spotify:refresh",@"New",@[@{@"title":@"Same song",@"uri":uri,@"kind":@2}]);
    lists=nil; edits=nil;
    assert(dj_mix_attrs("/new/local/file",uri.UTF8String));
    assert(dj_row_value(0)==122.25 && [record[@"key"] isEqual:@"3B"]);
    float bpm=0;int num=0,major=0;
    dj_mix_override("/new/local/file",uri.UTF8String,&bpm,&num,&major);
    assert(bpm==122.25 && num==3 && major);
    assert(!dj_mix_attrs("/new/local/file","spotify:track:two"));
    assert(saveMix(identifier,0,@"8A")==9);
    dj_mix_override("",uri.UTF8String,&bpm,&num,&major);
    assert(bpm==0 && num==8 && !major);
    assert(saveMix(identifier,122,nil)==9);
    dj_mix_override("",uri.UTF8String,&bpm,&num,&major);
    assert(bpm==122 && num==0);
    assert(saveMix(identifier,0,nil)==9 && !dj_mix_attrs("",uri.UTF8String));
    assert(dj_track_attrs("/some/track")==5);
    damaged=YES;
    assert(saveMix(identifier,128,@"2A")==-2 && !dj_mix_attrs("",uri.UTF8String));
    dj_playlist_batch_begin();
    dj_playlist_import(@"db:3",@"Three",@[@{@"title":@"Unsaved"}]);
    assert(!dj_playlist_batch_end() && dj_lists_count()==5);
    puts("PASS mixed playlists, persistent colours, sync isolation, stable reorder and removal");
} }
