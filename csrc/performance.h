// Engine-only performance commands. The render thread never touches AppKit or MIDI.
static AudioDeviceID selected_output;

uint32_t dj_output_device(void) { return selected_output; }
int dj_output_running(void) {
    UInt32 started=0,size=sizeof started;
    return G.audio_running && G.output_unit && AudioUnitGetProperty(G.output_unit,
        kAudioOutputUnitProperty_IsRunning,kAudioUnitScope_Global,0,&started,&size)==noErr && started;
}
static void close_master(void) {
    if (!G.output_unit) return;
    AudioOutputUnitStop(G.output_unit);
    AudioUnitUninitialize(G.output_unit);
    AudioComponentInstanceDispose(G.output_unit);
    G.output_unit=NULL;
    G.audio_running=false;
}

int dj_route_output(uint32_t device,int mode,int master,int phones) {
    if (dj_is_recording()) return -1;
    if (mode<0 || mode>BoothPairs || (mode==BoothPairs && (!device || master==phones ||
         (unsigned)master>=BoothMaxChannels/2 || (unsigned)phones>=BoothMaxChannels/2))) return 0;
    // A splitter must stay pinned to the selected interface. Following the
    // system default across a disconnect could expose the cue on speakers.
    if (mode==BoothSplit && !device) {
        AudioObjectPropertyAddress def={kAudioHardwarePropertyDefaultOutputDevice,kAudioObjectPropertyScopeGlobal,kAudioObjectPropertyElementMain};
        UInt32 size=sizeof device;
        if (AudioObjectGetPropertyData(kAudioObjectSystemObject,&def,0,NULL,&size,&device) || !device) return 0;
    }
    if (device) {
        UInt32 alive=0,sz=sizeof alive;
        AudioObjectPropertyAddress addr={kAudioDevicePropertyDeviceIsAlive,kAudioObjectPropertyScopeGlobal,kAudioObjectPropertyElementMain};
        if (AudioObjectGetPropertyData(device,&addr,0,NULL,&sz,&alive) || !alive) return 0;
    }
    if (mode!=BoothPairs) {master=0;phones=1;}
    if (dj_output_running() && selected_output==device && booth.mode==mode &&
        booth.masterPair==master && booth.cuePair==phones) return 1;
    int previous=booth.mode,oldMaster=booth.masterPair,oldPhones=booth.cuePair;
    close_master();
    memset(booth.delay,0,sizeof booth.delay);
    memset(booth.gate,0,sizeof booth.gate);
    booth.gain=0;
    booth.mode=mode;booth.masterPair=master;booth.cuePair=phones;
    start_coreaudio(device);
    if (G.audio_running) { selected_output=device; return 1; }
    close_master();
    booth.mode=previous;booth.masterPair=oldMaster;booth.cuePair=oldPhones;
    start_coreaudio(selected_output);
    if (!G.audio_running) close_master();
    return 0;
}

int dj_set_output(uint32_t device) {
    return dj_route_output(device,booth.mode,booth.masterPair,booth.cuePair);
}

int dj_play_both(void) {
    int base=dj_deck_base();
    pthread_mutex_lock(&G.audio_mu);
    if (!G.decks[base].active || !G.decks[base+1].active) {
        pthread_mutex_unlock(&G.audio_mu);
        return 0;
    }
    bool start = !(G.decks[base].playing && G.decks[base+1].playing);
    for (int i = base; i < base+2; ++i) {
        Deck *d = &G.decks[i];
        d->scrub_active = false;
        if (start && d->fx.reverse && d->pos <= 1) d->pos = d->active->frames - 5;
        if (start && !d->fx.reverse && d->pos >= d->active->frames - 10) d->pos = d->cue_main;
        d->playing = start;
        if (start) d->scrub_vel = (d->fx.reverse ? -1 : 1) * (1.0 + d->pitch);
        sync_deck_atomics(d);
    }
    pthread_mutex_unlock(&G.audio_mu);
    return start ? 1 : 2;
}

// Duplicated decks share read-only samples but have independent beat grids.
static AudioTrackBuf *clone_track(AudioTrackBuf *source) {
    AudioTrackBuf *copy = malloc(sizeof *copy);
    if (!copy) return NULL;
    size_t offset = offsetof(AudioTrackBuf, pcm);
    memcpy((char *)copy + offset, (char *)source + offset, sizeof *copy - offset);
    copy->owner = source->owner ? source->owner : source;
    track_buf_retain(copy->owner);
    atomic_init(&copy->refcount, 1);
    return copy;
}

int dj_replace_deck(int di, int mode, int locked) {
    pthread_mutex_lock(&G.ui_mu);
    pthread_mutex_lock(&G.audio_mu);
    int result = 0;
    AudioTrackBuf *old = NULL, *expired = NULL;
    if (mode == 2) di = undo_load.deck;
    if (di < 0 || di >= DJ_DECKS) goto done;
    Deck *d = &G.decks[di], *src = &G.decks[di^1];
    if (locked && d->playing) { result = -1; goto done; }
    AudioTrackBuf *next = NULL;
    if (mode == 1) {
        if (!src->active || src->buffering || !(next = clone_track(src->active))) goto done;
    }
    old = d->active;
    if (mode == 2) {
        next = undo_load.track;
        undo_load.deck = -1;
        undo_load.track = NULL;
        d->pos = undo_load.pos;
        d->cue_main = undo_load.cue;
        d->pitch = undo_load.pitch;
        memcpy(d->hot_cues, undo_load.hot, sizeof d->hot_cues);
    } else {
        expired = remember_load(d, di);
        d->pos = next ? src->pos : 0;
        d->cue_main = next ? src->cue_main : 0;
        d->pitch = next ? src->pitch : 0;
        for (int i=0; i<DJ_MAX_CUES; i++) d->hot_cues[i] = next ? src->hot_cues[i] : -1;
    }
    release_followers(di);
    ++G.deck_request[di];
    d->playing = mode == 1 && src->playing;
    d->scrub_vel = d->playing ? src->scrub_vel : 0;
    d->scrub_env = 0;
    d->nudge = 0;
    d->fx = (Performance){0};
    d->loop_start = d->loop_end = 0;
    d->loop_beats = 4;
    d->loop_active = d->loading = d->buffering = d->grid_edited = d->synced = false;
    d->scrub_active = d->kl_inited = d->kl_was_active = false;
    d->xfade_rem = 0;
    d->active = d->ui_active = next;
    track_buf_retain(next);
    uint64_t generation = atomic_load(&d->a_wave_gen) + 1;
    if (next) next->generation = generation;
    else {
        atomic_store(&d->a_wave_gen, generation);
        atomic_store(&d->a_dur_frames, 0);
        atomic_store_f32(&d->a_bpm, 0);
        atomic_store_f32(&d->a_first_beat_sec, 0);
        atomic_store(&d->a_cam_num, 0);
    }
    str_copy(d->load_status, sizeof d->load_status, next ? "Ready" : "Drag a track here");
    sync_deck_atomics(d);
    result = 1;
done:
    pthread_mutex_unlock(&G.audio_mu);
    pthread_mutex_unlock(&G.ui_mu);
    track_buf_release(old);
    track_buf_release(old);
    track_buf_release(expired);
    return result;
}

int dj_last_deck(void) {
    pthread_mutex_lock(&G.ui_mu);
    int n = last_deck;
    pthread_mutex_unlock(&G.ui_mu);
    return n;
}

void dj_assign_local(int pad, const char *path, const char *title) {
    if (pad >= 0 && pad < DJ_MAX_PADS && path && path[0] == '/') launch_pad_download(pad,title,path);
}

static void finish_slip(Deck *d) {
    if (d->fx.rolling || d->fx.censor) begin_deck_xfade(d, d->fx.slip);
    d->fx.rolling = d->fx.censor = false;
}

// Returns the selected loop slot or zero for a missing track.
int dj_perform(int di, const char *action, int arg, int down) {
    if (di < 0 || di >= DJ_DECKS) return 0;
    pthread_mutex_lock(&G.audio_mu);
    Deck *d = &G.decks[di];
    Performance *f = &d->fx;
    if (!d->active) { pthread_mutex_unlock(&G.audio_mu); return 0; }
    int slot = f->slot;
    if (!strcmp(action,"bend")) f->bend = down ? arg * 0.06f : 0;
    else if (!strcmp(action,"reverse") && down) {
        f->reverse = !f->reverse;
        if (f->reverse && d->pos <= 1) d->pos = d->active->frames - 5;
        d->scrub_vel = (f->reverse ? -1 : 1) * (1.0 + d->pitch);
    } else if (!strcmp(action,"censor") || !strcmp(action,"roll")) {
        bool roll = !strcmp(action,"roll");
        if (down) {
            finish_slip(d);
            f->slip = d->pos;
            f->rolling = roll;
            f->censor = !roll;
            f->roll_start = d->pos;
            double beat = DJ_SAMPLE_RATE * 60.0 / (d->active->bpm > 40 ? d->active->bpm : 120);
            f->roll_end = fmin(d->active->frames-4, d->pos + beat * loop_beats_to_double(arg));
        } else if (roll ? f->rolling : f->censor) finish_slip(d);
    } else if (down && !strcmp(action,"slot")) {
        f->slot = (slot + arg + 8) % 8;
        f->loop_edit = true;
    } else if (down && !strcmp(action,"reloop")) {
        if (f->ends[slot] > f->starts[slot]+400) {
            d->loop_start = f->starts[slot];
            d->loop_end = f->ends[slot];
            d->loop_active = true;
            begin_deck_xfade(d, d->loop_start);
        } else if (d->loop_end > d->loop_start+400) {
            d->loop_active = true;
            begin_deck_xfade(d, d->loop_start);
        }
    } else if (down && (!strcmp(action,"in") || (!strcmp(action,"cueIn") && (d->loop_active || f->loop_edit)))) {
        f->starts[slot] = d->pos;
        f->loop_edit = true;
        if (d->loop_active && d->pos < d->loop_end-400) d->loop_start = d->pos;
        else d->loop_active = false;
    } else if (down && !strcmp(action,"out")) {
        if (d->pos > f->starts[slot]+400) {
            d->loop_start = f->starts[slot];
            d->loop_end = f->ends[slot] = d->pos;
            d->loop_active = true;
            f->loop_edit = false;
        } else f->loop_edit = true;
    } else if (down && !strcmp(action,"nextCue")) {
        for (int i=0;i<DJ_MAX_CUES;i++) if (d->hot_cues[i] < 0) { d->hot_cues[i] = d->pos; break; }
    } else if (down && (!strcmp(action,"cueIn") || !strcmp(action,"tempCue"))) {
        d->cue_main = d->pos;
    }
    sync_deck_atomics(d);
    int result = f->slot + 1;
    pthread_mutex_unlock(&G.audio_mu);
    return result;
}
