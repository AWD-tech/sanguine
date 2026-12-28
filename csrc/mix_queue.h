// Main run loop only. Queue entries remain visible until playback begins.
// The loader checks the takeover token again before publishing decoded PCM.
#import "mix_api.h"

static NSMutableArray<NSDictionary *> *mixQueue;
static NSInteger mixRevision;
int dj_mix_enqueue(const char *path,const char *title,const char *artist,const char *genre) {
    if (![NSThread isMainThread] || !path || path[0]!='/' || strlen(path)>=DJ_STR_PATH || mixQueue.count>=500)
        return 0;
    NSString *file=[NSString stringWithUTF8String:path];
    BOOL directory=NO;
    NSFileManager *fm=NSFileManager.defaultManager;
    if (!file || ![fm fileExistsAtPath:file isDirectory:&directory] || directory || ![fm isReadableFileAtPath:file])
        return 0;
    if (!mixQueue) mixQueue=[NSMutableArray array];
    NSString *name=title && *title ? [NSString stringWithUTF8String:title] : nil;
    [mixQueue addObject:@{@"file":file, @"title":name?:file.lastPathComponent,
       @"artist":[NSString stringWithUTF8String:artist?:""]?:@"", @"genre":[NSString stringWithUTF8String:genre?:""]?:@""}];
    ++mixRevision;
    return (int)mixQueue.count;
}

typedef enum { QueueIdle, QueueNext, QueueLoading, QueueReady, QueueFading } MixStage;
@interface DJMixQueue : NSObject {
    MixStage stage;
    int source,target;
    uint64_t token,sourceID,targetID;
}
@property(nonatomic,copy) NSString *message;
- (BOOL)running;
- (void)start:(int)base status:(const MixStatus *)s;
- (void)stop:(NSString *)message;
- (void)tick:(const MixStatus *)s bars:(int)bars blend:(BOOL)blend;
@end

@implementation DJMixQueue
- (BOOL)running { return stage!=QueueIdle; }
- (void)stop:(NSString *)message {
    if (stage!=QueueIdle) dj_mix_stop();
    stage=QueueIdle;
    self.message=message;
}
- (void)start:(int)base status:(const MixStatus *)s {
    if (!mixQueue.count || stage!=QueueIdle) return;
    if (s->fading || (s->deck[base].playing && s->deck[base+1].playing) ||
        s->deck[base^2].playing || s->deck[base^3].playing) {
        self.message=@"Leave just one deck playing in the selected pair, or pause all decks.";
        return;
    }
    token=s->takeover;
    source=s->deck[base].playing ? base : s->deck[base+1].playing ? base+1 : -1;
    sourceID=source<0 ? 0 : s->deck[source].generation;
    target=source<0 ? base : source^1;
    stage=QueueNext;
}
- (void)advance {
    source=target;
    sourceID=targetID;
    target^=1;
    [mixQueue removeObjectAtIndex:0];
    ++mixRevision;
    if (mixQueue.count) stage=QueueNext;
    else {
        stage=QueueIdle;
        self.message=@"Last song playing. Add more tracks to start another queue.";
    }
}
- (void)tick:(const MixStatus *)s bars:(int)bars blend:(BOOL)blend {
    if (stage==QueueIdle) return;
    const MixDeck *a=source<0 ? NULL : s->deck+source,*b=s->deck+target;
    if (s->takeover!=token || !mixQueue.count || b->controlled ||
        (a && (a->controlled || a->loading || a->generation!=sourceID)) ||
        s->deck[target^2].playing || s->deck[target^3].playing) {
        [self stop:@"Automix stopped after a deck or fader change."];
        return;
    }
    if (stage==QueueFading) {
        if (b->generation!=targetID || b->loading) [self stop:@"Deck changed. Automix stopped."];
        else if (!s->fading) {
            if (b->playing && !a->playing) [self advance];
            else [self stop:@"Playback changed. Automix stopped."];
        }
        return;
    }
    if (b->playing || s->fading || (a && !a->playing && !a->ended)) {
        [self stop:@"Playback changed. Automix stopped."];
        return;
    }
    NSDictionary *track=mixQueue.firstObject;
    NSString *path=track[@"file"];
    if (stage==QueueNext) {
        if (b->loading) { [self stop:@"Wait for both decks to finish loading."]; return; }
        targetID=b->generation;
        dj_mix_load(target,token,path.UTF8String,[track[@"title"] UTF8String],
                    [track[@"artist"] UTF8String],[track[@"genre"] UTF8String]);
        stage=QueueLoading;
        self.message=[NSString stringWithFormat:@"Loading deck %d · %@",target+1,track[@"title"]];
        return;
    }
    if (stage==QueueLoading && b->loading) return;
    if (!b->loaded || b->loading || strcmp(b->path,path.UTF8String) ||
        (stage==QueueLoading ? b->generation==targetID : b->generation!=targetID)) {
        [self stop:@"Couldn’t load the queued file or the deck changed. Check the first item."];
        return;
    }
    targetID=b->generation;
    stage=QueueReady;
    if (!a || !a->playing) {
        if (dj_mix_play(target,targetID)) [self advance];
        else [self stop:@"Deck unavailable. Stop scratching or turn off vinyl control."];
        return;
    }
    int result=dj_mix_begin(source,bars,blend,1);
    if (result==1) stage=QueueFading;
    else if (!result) [self stop:@"Transition unavailable. Check playback and vinyl control."];
    else self.message=[NSString stringWithFormat:@"Deck %d ready · %.0f seconds left on deck %d",
                                target+1,fmax(0,a->remaining),source+1];
}
@end
