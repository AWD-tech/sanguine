// Included by dj_engine.c. Only the current audio_mu owner produces events.
// The SQLite worker drains this fixed-size ring without touching audio_mu.
#include "library.h"
#include <CommonCrypto/CommonDigest.h>
enum { LIB_QUEUE=256 };
static struct {
    LibraryEvent events[LIB_QUEUE];
    _Atomic uint32_t write, read;
    _Atomic bool enabled;
} library_queue;

typedef struct {
    AudioTrackBuf *loaded;
    uint64_t frames, heard;
    LibraryRecall marks;
    bool logged;
} LibraryDeck;
static LibraryDeck library_decks[DJ_DECKS];

static void library_start(void) {
    memset(library_decks,0,sizeof library_decks);
    dj_library_open();
    atomic_store(&library_queue.enabled,true);
}
static void library_stop(void) {
    atomic_store(&library_queue.enabled,false);
    dj_library_close();
}

static LibraryEvent *library_reserve(void) {
    uint32_t w=atomic_load_explicit(&library_queue.write,memory_order_relaxed);
    if (w-atomic_load_explicit(&library_queue.read,memory_order_acquire)>=LIB_QUEUE) return NULL;
    return &library_queue.events[w%LIB_QUEUE];
}

static void library_commit(void) {
    atomic_fetch_add_explicit(&library_queue.write,1,memory_order_release);
}

bool dj_library_next(LibraryEvent *out) {
    uint32_t r=atomic_load_explicit(&library_queue.read,memory_order_relaxed);
    if (r==atomic_load_explicit(&library_queue.write,memory_order_acquire)) return false;
    *out=library_queue.events[r%LIB_QUEUE];
    return true;
}

void dj_library_ack(void) {
    atomic_fetch_add_explicit(&library_queue.read,1,memory_order_release);
}

int dj_library_snapshot(LibraryTrack *tracks,int capacity) {
    pthread_mutex_lock(&G.data_mu);
    int count=G.lib_count<capacity ? G.lib_count : capacity;
    for (int i=0;i<count;i++) {
        const LibraryEntry *e=&G.lib[i];
        LibraryTrack *t=&tracks[i];
        memcpy(t->path,e->path,sizeof t->path);
        memcpy(t->title,e->title,sizeof t->title);
        memcpy(t->artist,e->artist,sizeof t->artist);
        memcpy(t->genre,e->genre,sizeof t->genre);
        t->bpm=e->bpm; t->key=e->camelot_num; t->major=e->camelot_maj; t->source=e->source;
    }
    pthread_mutex_unlock(&G.data_mu);
    return count;
}

void dj_library_reset_plays(void) {
    pthread_mutex_lock(&G.audio_mu);
    for (int i=0;i<DJ_DECKS;i++) {
        library_decks[i].heard=0;
        library_decks[i].logged=false;
    }
    pthread_mutex_unlock(&G.audio_mu);
}

// Called by the background loader before it acquires any engine locks. Sample
// several PCM regions so moving a local file keeps its markers. A growing
// cache entry instead uses its stable path, shared by all its buffer swaps.
static LibraryRecall library_read(AudioTrackBuf *tb) {
    LibraryRecall result={0};
    if (!atomic_load(&library_queue.enabled) || !tb->path[0] || !tb->frames || !tb->pcm) return result;
    uint8_t hash[CC_SHA256_DIGEST_LENGTH];
    size_t n=strlen(G.cache_dir);
    if (n && !strncmp(tb->path,G.cache_dir,n) && tb->path[n]=='/') {
        CC_SHA256(tb->path,(CC_LONG)strlen(tb->path),hash);
    } else {
        const uint64_t size=tb->frames<1024 ? tb->frames : 1024;
        struct { uint64_t frames; float sample[8][2048]; } fingerprint={.frames=tb->frames};
        for (int i=0;i<8;i++) {
            uint64_t start=(tb->frames-size)*i/7;
            memcpy(fingerprint.sample[i],tb->pcm+2*start,size*2*sizeof(float));
        }
        CC_SHA256(&fingerprint,sizeof fingerprint,hash);
    }
    for (size_t i=0;i<sizeof hash;i++) snprintf(tb->library_id+2*i,3,"%02x",hash[i]);
    dj_library_lookup(tb->library_id,tb->path,tb->bpm,tb->camelot_num,tb->camelot_maj,&result);
    // Keep the crate table and main browser in agreement after a reload.
    LibraryPair grid=result.item[LIB_GRID];
    if ((result.valid&(1u<<LIB_GRID)) && grid.a>20 && grid.a<=400 && grid.b>=0 && grid.b*DJ_SAMPLE_RATE<tb->frames) {
        pthread_mutex_lock(&G.data_mu);
        for (int i=0;i<G.lib_count;i++) if (!strcmp(G.lib[i].path,tb->path)) {
            G.lib[i].bpm=grid.a;
            refresh_spotify_metadata_locked(&G.lib[i]);
            atomic_fetch_add(&G.lib_gen,1);
            break;
        }
        pthread_mutex_unlock(&G.data_mu);
    }
    return result;
}

static LibraryRecall library_marks(Deck *d) {
    LibraryRecall m={0};
    for (int i=0;i<8;i++) {
        m.item[i].a=d->hot_cues[i];
        m.item[i+LIB_LOOP]=(LibraryPair){d->fx.starts[i],d->fx.ends[i]};
    }
    m.item[LIB_LAST]=(LibraryPair){d->loop_start,d->loop_end};
    m.item[LIB_SELECTED]=(LibraryPair){d->fx.slot,d->loop_beats};
    m.item[LIB_MAIN].a=d->cue_main;
    if (d->grid_edited) m.item[LIB_GRID]=(LibraryPair){d->active->bpm,d->active->first_beat_sec};
    return m;
}

static void library_remember_loops(Deck *d) {
    AudioTrackBuf *tb=d->active;
    memcpy(tb->library_loops,d->fx.starts,sizeof d->fx.starts);
    memcpy(tb->library_loops+8,d->fx.ends,sizeof d->fx.ends);
    tb->library_loops[16]=d->loop_start;
    tb->library_loops[17]=d->loop_end;
    tb->library_slot=d->fx.slot;
    tb->library_beats=d->loop_beats;
    tb->library_grid=d->grid_edited;
}

// Preserve in-flight user edits on buffered tracks. Only apply markers when
// their destination has become playable, never jump a playing deck on refill.
static void library_restore(Deck *d,LibraryRecall *r,bool growing) {
    if (!atomic_load(&library_queue.enabled)) return;
    LibraryDeck *ld=&library_decks[d-G.decks];
    AudioTrackBuf *tb=d->active;
    if (!growing) *ld=(LibraryDeck){0};
    for (int i=0;i<LIB_ITEMS;i++) {
        if (!(r->valid&(1u<<i))) continue;
        double a=r->item[i].a,b=r->item[i].b;
        if (!isfinite(a) || !isfinite(b) || a<0) continue;
        if (i==LIB_GRID) {
            if (a>20 && a<=400 && b>=0 && b*DJ_SAMPLE_RATE<tb->frames && (!growing || !d->grid_edited)) {
                tb->bpm=a; tb->first_beat_sec=b; d->grid_edited=true;
                if (!growing) d->pos=d->cue_main=b*DJ_SAMPLE_RATE;
            }
        } else if (i==LIB_SELECTED) {
            if (!growing && a<8 && (b==-4 || b==-2 || (b>=1 && b<=32))) {
                d->fx.slot=(int)a; d->loop_beats=(int)b;
            }
        } else if (i==LIB_MAIN || i<LIB_LOOP) {
            if (a>=tb->frames || (growing && a<ld->frames)) continue;
            if (i==LIB_MAIN) {
                if (!growing) d->pos=d->cue_main=a;
                else if (d->cue_main==0) d->cue_main=a;
            } else if (!growing || d->hot_cues[i]<0) d->hot_cues[i]=a;
        } else if (b>a+400 && b<=tb->frames && (!growing || b>ld->frames)) {
            if (i==LIB_LAST) {
                if (!growing || !d->loop_end) { d->loop_start=a; d->loop_end=b; }
            } else if (!growing || !d->fx.ends[i-LIB_LOOP]) {
                d->fx.starts[i-LIB_LOOP]=a; d->fx.ends[i-LIB_LOOP]=b;
            }
        }
    }
    ld->loaded=tb;
    ld->frames=tb->frames;
    ld->marks=library_marks(d);
    library_remember_loops(d);
}

// This also runs at the end of a render block. No allocations, DB calls,
// dispatch, or extra locking. A full ring retries changes on the next sync.
static void library_observe(Deck *d) {
    if (!atomic_load_explicit(&library_queue.enabled,memory_order_relaxed)) return;
    LibraryDeck *ld=&library_decks[d-G.decks];
    AudioTrackBuf *tb=d->active;
    if (!tb) { *ld=(LibraryDeck){0}; return; }
    if (ld->loaded!=tb) {
        // Undo and duplicate bypass publish_track.
        memcpy(d->fx.starts,tb->library_loops,sizeof d->fx.starts);
        memcpy(d->fx.ends,tb->library_loops+8,sizeof d->fx.ends);
        d->loop_start=tb->library_loops[16];
        d->loop_end=tb->library_loops[17];
        d->fx.slot=tb->library_slot;
        d->loop_beats=tb->library_beats ? tb->library_beats : 4;
        d->grid_edited=tb->library_grid;
        *ld=(LibraryDeck){.loaded=tb,.frames=tb->frames,.marks=library_marks(d)};
        return;
    }
    LibraryRecall current=library_marks(d);
    if (!memcmp(current.item,ld->marks.item,sizeof current.item)) return;
    library_remember_loops(d);
    LibraryEvent *e=library_reserve();
    if (!e || !tb->library_id[0]) return;
    for (int i=0;i<LIB_ITEMS;i++) {
        if (memcmp(&current.item[i],&ld->marks.item[i],sizeof(LibraryPair))) current.valid|=1u<<i;
    }
    e->started=0;
    e->changes=current;
    memcpy(e->id,tb->library_id,sizeof e->id);
    library_commit();
    ld->marks=current;
}

// A load, muted channel or headphone-only preview never qualifies. Count a
// track after one second of audible master signal, once per load per set.
static inline void library_played(int di,Deck *d,float level) {
    LibraryDeck *ld=&library_decks[di];
    if (ld->logged || !d->playing || d->scrub_active || level<0.0001f ||
        !atomic_load_explicit(&library_queue.enabled,memory_order_relaxed)) return;
    if (++ld->heard<DJ_SAMPLE_RATE) return;
    LibraryEvent *e=library_reserve();
    if (!e) return;
    AudioTrackBuf *tb=d->active;
    e->started=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    e->deck=di;
    LibraryTrack *t=&e->track;
    memcpy(t->path,tb->path,sizeof t->path);
    memcpy(t->title,tb->title,sizeof t->title);
    memcpy(t->artist,tb->artist,sizeof t->artist);
    memcpy(t->genre,tb->genre,sizeof t->genre);
    t->bpm=tb->bpm;
    t->key=tb->camelot_num;
    t->major=tb->camelot_maj;
    ld->logged=true;
    library_commit();
}
