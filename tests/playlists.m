#import "../csrc/playlists.m"
#import <assert.h>
void dj_lib_add_local_file(const char *p) { abort(); }
void dj_edit_tempo(const char *p) { abort(); }
void dj_reanalyze_path(const char *p) { abort(); }
int dj_stem_prepare_path(const char *p) { abort(); }
int main(void) { @autoreleasepool {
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
    damaged=YES;
    dj_playlist_batch_begin();
    dj_playlist_import(@"db:3",@"Three",@[@{@"title":@"Unsaved"}]);
    assert(!dj_playlist_batch_end() && dj_lists_count()==4);
    puts("PASS mixed playlists, persistent colours, sync isolation, stable reorder and removal");
} }
