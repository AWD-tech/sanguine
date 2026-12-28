#import "../csrc/library.m"
#import <assert.h>

// No engine calls or user library. Each store represents a different Mac.
bool dj_library_next(LibraryEvent *event) { return false; }
void dj_library_ack(void) {}
static NSString *audio, *folder, *alice, *bob;

static sqlite3 *newStore(void) {
    sqlite3 *db=NULL;
    assert(sqlite3_open(":memory:",&db)==SQLITE_OK);
    store=db;
    assert(cueExec("CREATE TABLE markers(audio TEXT,item INTEGER,a REAL,b REAL,PRIMARY KEY(audio,item))"));
    cueStart();
    assert(!cueRoot && !cueTimer);
    return db;
}
static void put(int item,double a,double b) {
    sqlite3_stmt *s=prepare("INSERT OR REPLACE INTO markers VALUES(?,?,?,?)");
    assert(cueWrite(s,@[audio,@(item),@(a),@(b)]));
    sqlite3_finalize(s);
}
static double get(int item) {
    sqlite3_stmt *s=prepare("SELECT a FROM markers WHERE item=?");
    sqlite3_bind_int(s,1,item);
    double value=sqlite3_step(s)==SQLITE_ROW?sqlite3_column_double(s,0):-999;
    sqlite3_finalize(s);
    return value;
}
static int cycle(sqlite3 *db,NSString *peer) {
    store=db; cuePeer=peer;
    int count=-1;
    NSArray *rows=cueMerge(cueReadFolder(folder,peer),&count);
    assert(rows && cuePublish(folder,peer,rows));
    return count;
}
int main(void) {
    @autoreleasepool {
        audio=[@"e" stringByPaddingToLength:64 withString:@"e" startingAtIndex:0];
        alice=@"AAAAAAAA-1111-1111-1111-111111111111";
        bob=@"BBBBBBBB-2222-2222-2222-222222222222";
        folder=[@(getenv("HOME")) stringByAppendingPathComponent:@"Sanguine Cues v1"];
        dispatch_sync(libraryQueue(),^{
            sqlite3 *A=newStore();
            put(0,2048,0); put(LIB_GRID,94,0); put(LIB_MAIN,320,0);
            sqlite3 *B=newStore();
            put(8,512,4096);
            assert(!cycle(A,alice));
            assert(cycle(B,bob)==2 && get(0)==2048 && get(LIB_MAIN)==320 && get(LIB_GRID)==-999);
            assert(cycle(A,alice)==1 && get(8)==512);
            assert(!cycle(B,bob));
            store=A; put(0,3000,0); put(1,128,0);
            store=B; put(0,9000,0); put(8,0,0);
            assert(!cycle(A,alice));
            assert(cycle(B,bob)==1 && get(0)==9000 && get(1)==128);
            assert(cycle(A,alice)==2 && get(0)==9000 && get(8)==0);
            put(8,2400,4800);
            assert(cueUndo()==1 && get(0)==3000 && get(8)==2400);
            assert(!cycle(A,alice));
            assert(cycle(B,bob)==2 && get(0)==3000 && get(8)==2400);
            put(1,-1,0);
            assert(!cycle(B,bob));
            assert(cycle(A,alice)==1 && get(1)==-1);
            assert(!cueValid(@[audio,@17,@120,@0,@1,alice]));
            assert(!cueValid(@[@"/Users/secret",@0,@1,@0,@1,alice]));
            NSString *bad=[folder stringByAppendingPathComponent:[NSUUID.UUID.UUIDString stringByAppendingPathExtension:@"json"]];
            assert([@"{}" writeToFile:bad atomically:YES encoding:NSUTF8StringEncoding error:nil]);
            assert(!cueReadFolder(folder,alice));
            assert([NSFileManager.defaultManager removeItemAtPath:bad error:nil]);
            cueChoose(@(getenv("HOME")));
            assert(cueRoot && cueTimer);
            cueStop(); cueStart();
            assert(cueRoot && cueTimer);
            cueChoose(nil); cueStop(); cueStart();
            assert(!cueTimer && !cueRoot);
            cueStop(); store=NULL;
            assert(sqlite3_close(A)==SQLITE_OK && sqlite3_close(B)==SQLITE_OK);
        });
        puts("Cue sync passed across isolated stores, conflicts, undo, clears, validation and opt-out");
    }
}
