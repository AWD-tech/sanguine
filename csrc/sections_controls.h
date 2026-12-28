// Control thread only. Never expose pointers to the loader's interchangeable buffers.
int dj_section_snapshot(int di,SGSectionSnapshot *out) {
    if (!out) return 0;
    *out=(SGSectionSnapshot){.current=-1};
    if ((unsigned)di>=DJ_DECKS) return 0;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d=&G.decks[di];
    AudioTrackBuf *t=d->active;
    if (t) {
        out->map=t->sections;
        out->chain=d->fx.chain;
        str_copy(out->title,sizeof out->title,t->title);
        out->frames=t->frames;
        out->generation=t->generation;
        out->position=d->pos;
        out->bpm=t->bpm;
        out->playing=d->playing;
        out->controlled=booth_controlled(di);
        out->buffering=d->buffering;
        for (int i=0;i<out->map.count;i++) {
            out->map.frame[i]=section_frame(t,i);
            if (out->map.frame[i]<=d->pos) out->current=i;
        }
        for (int i=0;i<DJ_MAX_CUES;i++) out->cues+=d->hot_cues[i]>=0;
    }
    pthread_mutex_unlock(&G.audio_mu);
    return out->frames>0;
}

static bool section_busy(int di) {
    Deck *d=&G.decks[di];
    return booth_controlled(di) || d->scrub_active || d->fx.reverse || d->fx.censor ||
           d->fx.rolling || d->nudge!=0 || d->fx.bend!=0;
}

// Align the next two actual boundaries in wall-clock time. Never start a
// stopped deck, move the other deck, or silently sync to the end of a file.
static int section_align(int di) {
    int source=di^1;
    Deck *d=&G.decks[di], *other=&G.decks[source];
    AudioTrackBuf *t=d->active,*ref=other->active;
    if (!ref || other->buffering || ref->bpm<=40 || t->bpm<=40) return SGUnavailable;
    if (other->playing!=d->playing) return SGPlayMismatch;
    if (section_busy(source) || other->loop_active || d->loop_active ||
        (other->synced && other->sync_source!=di)) return SGTransportBusy;
    double next=section_next_boundary(ref,other->pos+1);
    if (next>=ref->frames) return SGNoMatch;
    float pitch=match_tempo(d,other);
    double ratio=(1.+pitch)/(1.+other->pitch);
    double beatRatio=t->bpm*ratio/ref->bpm;
    if (fmin(fabs(beatRatio-.5),fmin(fabs(beatRatio-1),fabs(beatRatio-2)))>.001) return SGNoMatch;
    double lead=(next-other->pos)*ratio, best=-1, start=0;
    for (int i=0;i<t->sections.count;i++) {
        double boundary=section_frame(t,i), target=boundary-lead;
        if (target>=start-.01 && (best<0 || fabs(target-d->pos)<fabs(best-d->pos)))
            best=fmax(0,target);
        start=boundary;
    }
    if (best<0) return SGNoMatch;
    d->pitch=pitch;
    d->sync_source=source;
    d->synced=true;
    follow_tempo(di,source);
    begin_deck_xfade(d,best);
    if (d->playing) d->scrub_vel=1.+pitch;
    if (d->fx.chain.count) section_arm(d);
    return 1;
}

static int section_fill(Deck *d) {
    int added=0;
    for (int pad=0;pad<DJ_MAX_CUES;pad++) {
        int idx=section_pad_index(d->active->sections.count,pad);
        if (idx<0) break;
        double frame=section_frame(d->active,idx);
        int empty=-1;
        bool exists=false;
        for (int j=0;j<DJ_MAX_CUES;j++) {
            if (d->hot_cues[j]<0) {
                if (empty<0) empty=j;
            } else if (fabs(frame-d->hot_cues[j])<.1*DJ_SAMPLE_RATE) exists=true;
        }
        if (empty<0) break;
        if (!exists) { d->hot_cues[empty]=frame; added++; }
    }
    return added;
}

int dj_section_action(int di,uint64_t generation,int command,int index) {
    if ((unsigned)di>=DJ_DECKS) return SGUnavailable;
    int result=SGUnavailable;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d=&G.decks[di];
    AudioTrackBuf *t=d->active;
    SGSectionChain *q=&d->fx.chain;
    if (!t || t->generation!=generation || d->buffering || !t->sections.count) goto done;
    if (command==SGClear) { q->count=0; result=1; }
    else if (command==SGFill) result=section_fill(d);
    else if (section_busy(di)) result=SGTransportBusy;
    else if (command==SGAlign) result=section_align(di);
    else if ((unsigned)index<(unsigned)t->sections.count) {
        if (command==SGJump) {
            q->count=0;
            d->loop_active=false;
            begin_deck_xfade(d,section_frame(t,index));
            result=1;
        } else if (command==SGAppend) {
            if (q->count>=SGChainSize) result=SGQueueFull;
            else {
                if (!q->count) section_arm(d);
                q->index[q->count++]=index;
                result=1;
            }
        }
    }
    if (result>0) sync_deck_atomics(d);
done:
    pthread_mutex_unlock(&G.audio_mu);
    return result;
}
