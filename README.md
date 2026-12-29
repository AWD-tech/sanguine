<div align="center">
  <img src="assets/icon_512.png" alt="" width="100">
  <h1>Sanguine</h1>
  <p><strong>Four decks and a sampler for Apple silicon Macs.</strong><br>
  Built by <a href="https://github.com/AWD-tech">AWD-tech</a> with <a href="https://blood-lang.org/">Blood</a> and Core Audio.</p>
  <p><a href="https://github.com/AWD-tech/sanguine/releases/latest/download/Sanguine-macOS-M-Series.dmg"><strong>Download the Mac beta</strong></a> · <a href="https://github.com/AWD-tech/sanguine/releases/latest">Release notes</a> · <a href="docs/BOOTH.md">Booth setup</a> · <a href="https://github.com/AWD-tech/sanguine/issues/new/choose">Report a bug</a></p>
</div>

![Sanguine playing four tracks with two waveforms, stem controls and the sampler visible](docs/images/sanguine.jpg)

## Play your first set

1. **Install.** On an Apple silicon Mac running macOS 12 or later, open the DMG and drag Sanguine into Applications. The beta is ad hoc signed. macOS may ask you to approve it in Privacy & Security.
2. **Load two tracks.** Choose Local Device or Import, then load a track on each deck. All four decks start empty. You can also import playlists, browse a local SoFTTSeek library or search YouTube.
3. **Start both decks.** Click **Both** or press **Space** in the Standard layout. Move the crossfader between the two tracks. Select **3 + 4** to mix in a second pair.
4. **Try a live edit.** On macOS 13 or later, choose **Stems → Prepare Stems** and tap **Drums** to take the beat out. Tap again to bring it back. Standard and High Quality download a 79 MB model on first use. Tracks must be fully loaded and eight minutes or shorter.
5. **Record.** Press **REC** to start and stop. Find your mix in `~/Music/Sanguine-Recordings`.

> **Hardware beta**
> We tested MIDI with virtual devices and relative vinyl control with synthetic timecode. Physical controllers, mixers and cue outputs still need testing. [Check your setup](docs/BOOTH.md) before playing live.

## Music sources

| Source | How it works |
| --- | --- |
| Local files | Scan Music and Downloads or import files and folders. |
| SoFTTSeek | Read the local library and follow changes in its download folders. |
| YouTube | Search by title or paste a link. Playback depends on video availability, yt-dlp and FFmpeg. Compatible transfers can play while buffering. |
| Playlists | Combine local, SoFTTSeek, YouTube and Spotify entries in the same playlist. Subscription playback is unavailable. |

Use audio you have permission to play and record. For optional YouTube tools, install [yt-dlp](https://github.com/yt-dlp/yt-dlp) and [FFmpeg](https://ffmpeg.org/) on your Mac.

## Playing a set

- Select **1 + 2** or **3 + 4** to bring a pair into view. The track buttons across the top play or pause individual decks. **Both** controls the visible pair in a single audio callback. MIDI mappings for numbered decks keep their physical assignments. The crossfader mixes 1 and 3 against 2 and 4.
- Use **Sync** to follow a playing deck. A playing partner in the same pair takes priority. Pitch changes on the leader also adjust its followers.
- Open **Studio → Cue** to choose stereo master, a DJ splitter or separate output pairs. Press **CUE** beside a track in the top strip for pre-fader monitoring. The transport cue button below the turntable still jumps to a cue point. See the [booth setup and testing guide](docs/BOOTH.md) for players, mixers, MIDI feedback and relative vinyl control.
- Open **FX + Key** for echo, delay, reverb or flanger. Each deck can run one effect, applied to the full mix or a prepared stem. Choose the beat interval for timed effects. Key Shift spans ±12 semitones. Key Sync targets the reference deck’s Camelot number and preserves major or minor mode. Vinyl speed takes priority during timecode control.
- Click **A**, **B**, **C** or **D** next to Pads. In FX Board, select a target pad and choose **File → Pad** to assign local audio. Each bank has separate volume and mute controls. In **POLY**, press the same pad repeatedly to layer the sound. Up to 64 voices can play at once. Switching banks lets triggered sounds finish. Sanguine saves successful sample assignments in Application Support.

## Set up your workspace

Click **2 Decks** to cycle through **4 Decks** and **Prep**. In the four-deck layout, click a channel title to focus its pair or drag a track directly onto a channel. Prep gives the library more space. Drag the handles between the waveforms, above the library and beside the sidebar. The mixer and library adapt as you resize the window or enter fullscreen. Use **A−** and **A+** above the track list to adjust text size. **Auto** restores automatic sizing. Sanguine remembers divider positions and text adjustments separately for each display.

Click the song key on the mixer, in the deck header or in the main library to switch between Camelot and musical names. **8B** becomes **Cmaj**, and **3A** becomes **Bbmin**. Click again to switch back. The display choice applies across the app and persists after you quit. Shift-click a mixer key for Open Key.

Use **−** and **+** to shift a deck by semitones. Click the signed offset beside the key to reset the pitch. **Key Sync** makes a one-time adjustment to the other deck in the pair. **Exact** matches its Camelot number. Major and minor stay intact, so mixed modes land on relative keys. **Closest** also considers adjacent compatible keys in the same mode and picks the smallest shift from the original track. **Re-sync** means the keys have moved apart. Cycle **All keys** to highlight related keys or turn colours off.

## Prepare and perform

- **Dual Browse** has two independent search fields and source menus. Select a left track and check **Match right to left**, or right-click any track in the main library and choose **Find Matches in Dual Browse**. Fit awards up to 45 points for key, 40 for tempo including half and double time, and 15 for genre. Missing fields earn no points. Select a local file and click its waveform to audition through split or multichannel Cue. The preview stays out of the master and recording.
- **Sections** estimates changes from audio energy and timing. Jump immediately or use **Chain** to queue sections for upcoming boundaries. **Fill empty cues** keeps existing hot cues. For **Phrase Sync**, play both decks or pause both first. Check the beatgrid if the estimated boundaries sound early or late.
- **Automix** includes individual level and balance controls for four prepared stems. The main crossfader and stem mutes still apply. Choose Sweep, Echo or Dissolve and a duration of 1–32 bars. **Blend tempo** moves between compatible tempos. Right-click local tracks to queue them or use **Add files**. Automix can replace the idle deck and keeps running with its panel closed. Press **Take over** for manual control.
- **Looper** has eight layers with independent volume, a 16-step pattern, and manual, automatic or deck timing. Replace a kit sound with a local clip up to 30 seconds and set its beat count. Clip pitch follows speed. Patterns and clips last for the session. Closing the window keeps loops running.
- **Send OSC** in Looper sends UDP to a chosen IPv4 address and port. The OSC bundle carries one float per address under `/sanguine/` for `bpm`, `beat`, `phase`, `deck`, `crossfader`, `level`, `looper` and `section`. Uncheck **Send OSC** to stop. The default is off.
- **Cue Sync** is optional. Choose the same trusted shared folder on both Macs, for example in iCloud Drive. Each Mac needs its own copy of the audio. Every 30 seconds Sanguine exchanges audio IDs, cue and loop positions and revision information. Reload a track to use received changes. **Undo replacements** restores overwritten markers where possible. Turning sync off leaves the shared files in place.

## Crates, sets and playlists

Start in **All Audio**. Click **+ New** beside Playlists or right-click a selection to create a playlist. Use Command-click for individual tracks and Shift-click for a range. Drag tracks onto a playlist or use **Add to Playlist**. Open a playlist and clear its search to reorder tracks by dragging. Right-click its name to rename, duplicate, move or delete it. Changes to a synced playlist become a local copy. A later sync can bring back a separate copy from the original source.

Right-click a track to choose a deck, edit track details, set a colour or manage local files. Edits are stored in Sanguine. Removing a track from a playlist leaves the source file intact. Removing it from the local library hides it for the session.

Right-click a Spotify or YouTube track and choose **Edit BPM & Key**. Enter BPM, choose a key by Camelot number or musical name, then save. These edits stay in Sanguine through sync. Clear the BPM or choose **Automatic** to restore detection. Reload a track to apply changes on deck. A locked local beatgrid takes priority.

Double-click the **Key** cell to edit a local key. Double-click the **BPM** cell of a local track to edit its beatgrid. Type the BPM, tap Space in time, or use Option + ↑ / ↓ to double or halve it. Adjust the first downbeat, then choose **Save & Lock**. **Use detected** restores automatic analysis. The lock survives rescans and reanalysis.

**Sync** refreshes the watched folders and playlists. **Spotify Sync** accepts public playlist, album or track links. The progress bar shows processed tracks, remaining tracks and failures. Choose **Retry sync** after an error. Public previews can omit tracks. Sanguine uses available export data and analyses matched local audio. A dash means a value is unavailable.

**Suggested Mixes** ranks tracks by key, tempo and genre, including half-time and double-time matches.

**Crates + Sets** opens editable smart crates and set history. Combine title, artist, genre, tempo range, key and source rules using all or any. Filters use the available track metadata. The app saves hot cues, main cue, grid edits and loop slots for local tracks. A set starts when the app launches or you choose New Set. History records one entry per load in each set after one second of audible master output. Headphone previews stay out of the history. Search the tracklist or export CSV.

**Playlists** imports Apple Music XML, CSV, tab-separated text and M3U/M3U8 files up to 32 MB. For service exports, use title and artist columns or a local file path. Sanguine matches unambiguous library entries. Use **Link local file** if a match is missing. **From Music** reads selected tracks in the Mac Music app with Automation permission. The playlist panel uses readable local files. Subscription audio from Apple Music, Spotify, TIDAL, SoundCloud and Beatport requires licensed provider playback integrations, which are unavailable in this build. The separate Spotify Sync tab uses existing local matches and YouTube search.

## Stems

Load a track and select **Stems → Prepare Stems** on any deck. Preparation runs in the background, one deck at a time. Prepare before a live mix. Once ready, tap **Vocal**, **Melody**, **Bass** or **Drums** to mute or restore each part. An × marks a muted part. **Acapella** isolates vocals, **Inst** removes them and **All** restores the original audio. Changing back to Hot Cues keeps the mix. A dot beside Stems shows that a part is muted. Studio → Hardware lets you learn the same actions on MIDI pads.

**FX + Key → Separation** sets the quality for future preparations. Reload an already prepared track to change its quality. Each mode keeps separate results. Choose Standard or High Quality if the larger model is unavailable.

- **Standard** uses a single pass with the [79 MB HTDemucs model](https://github.com/john-rocky/CoreML-Models/releases/tag/demucs-v1) on macOS 13 or later.
- **High Quality** averages two time-shifted passes with that same model. It takes longer and can reduce bleed.
- **HTDemucs FT** is experimental. [Raindog’s Core ML export](https://huggingface.co/raindog-audio-instruments/htdemucs-ft-fused-coreml) runs four specialist models together. It requires macOS 15 or later, a 411 MB download and 2 GB free for setup. The model card describes the provenance and licensing history.

Right-click a local track and choose **Prepare Stems** to prepare it without changing any deck. The queue shows progress, failures and remaining tracks. Load the track after preparation to use its saved stems. Enable automatic local preparation in **FX + Key** to prepare new loads automatically.

Sanguine checks each download’s SHA-256 before installation. Processing stays on the Mac. The local stem cache is shared across quality settings, holds up to 2 GiB and reserves 1 GiB of free storage. Decks can still use in-memory stems if saving fails. Duplicated decks share audio with independent mutes. The waveforms reflect the audible parts. Tracks must be fully loaded and eight minutes or shorter. Melody includes all remaining instruments. Separation may leave some bleed.

## Studio

Open **Studio** in the top bar to personalize Sanguine, map hardware, or see the keys.

- **Skins** includes Ultraviolet, Acid Lime, Tangerine, Bubblegum, Glacier and the original console. Customize 45 colors, your display name, corners and the library font. Export a JSON skin to share it. Text contrast adapts to each surface, including BPM and remaining time on the platters.
- **Keys** defaults to the standard DJ Pro layout. W and S control the decks separately. Space starts or pauses both loaded decks together. Switch to the Play layout for laptop mixing or choose Classic for the previous shortcuts.
- **Hardware** supports multiple MIDI inputs, 298 mapping targets and per-device assignments. The CDJ-3000 and DJM-A9 profiles use MIDI. Proprietary HID, onboard display integration and absolute needle positioning are unavailable. Test the actual hardware and routing before a performance.
- Prepare, hidden tracks and recorded cue sequences last for the session. Moving original files to the Mac Trash requires confirmation.

Finish recording and stop playback before installing. Existing users can click the version in the footer to check for updates. For a new install, download the Mac disk image and drag Sanguine into Applications.

### Keyboard details

See the [standard shortcut reference](https://support.serato.com/hc/en-us/articles/233087008-Keyboard-Shortcuts) and [Play reference](https://support.serato.com/hc/en-us/articles/360000657815). Sanguine uses US key positions. Choose the layout in Studio or press Option and the plus key to switch between Standard and Play. In Play, use Space and Return for individual decks and Shift-Space for both.

In Standard, K sets a temporary cue on the right deck. During loop editing or playback of a loop, it sets loop in. Shift-K always sets right loop in and Shift-I always sets the right temporary cue. Backslash records or stops a local cue and censor sequence. Shift-backslash replays it. These sequences do not import or export Serato Flip files. Escape exits a search field first, then asks before quitting.

### Connecting equipment

1. Connect USB devices and install any required vendor audio drivers. For Bluetooth MIDI, open Audio MIDI Setup from Studio and pair the device.
2. Use the player's MIDI software control mode and enable MIDI on the mixer. See the [CDJ-3000X guide](https://downloads.support.alphatheta.com/manuals/dj-players/CDJ-3000X/html/en/000_CDJ-3000X_IM_01_EN_DRI1956-A_en/Using_DJ_software/Using_DJ_software.htm) or [DJM-A9 manual](https://downloads.support.alphatheta.com/manuals/DJM_A9_DRI1785B_manual.pdf) for setup.
3. Choose each input in Studio → Hardware. Pick an action, click Learn, then press a pad or move a control. Repeat for each device. Marked inputs remain active. Select Disconnect all to stop them. Hardware sends MIDI notes, CC or pitch bend. Values use 7-bit resolution. Jog actions support relative and center-64 encoders.
4. Select the master output and monitor the first stereo pair at low volume. Check all four decks, pad retriggering and levels before a set.

## Build from source

Use an Apple silicon Mac, Xcode Command Line Tools and [Blood](https://github.com/anomalyco/blood) (tested with 0.0.21). The build targets macOS 12 or later.

```sh
git clone https://github.com/AWD-tech/sanguine.git
cd sanguine
blood check
blood test
sh build_app.sh
open ./Sanguine.app
```

Quit any other copy before opening the local build. The build script signs the app locally and includes yt-dlp if it is executable at `~/.local/bin/yt-dlp`.

| Area | Start here |
| --- | --- |
| Blood interface, state and shortcuts | [main.blood](main.blood), [ui_draw.blood](ui_draw.blood), [state.blood](state.blood), [controls.blood](controls.blood) |
| Native audio and hardware | [ffi.blood](ffi.blood), [engine](csrc/dj_engine.c), [routing](csrc/booth.h) |
| Track matching and stems | [suggest.blood](suggest.blood), [Core ML separation](csrc/stems.m) |

Sanguine is an independent project. [Anomaly](https://github.com/anomalyco) develops Blood. On-device separation uses [HTDemucs](assets/Demucs-LICENSE.txt) with Core ML exports from [John Rocky](https://github.com/john-rocky/CoreML-Models/releases/tag/demucs-v1) and [Raindog Audio Instruments](https://huggingface.co/raindog-audio-instruments/htdemucs-ft-fused-coreml).

## Regression tests

Run `blood check && blood test` to check the UI and mixing logic. Run `sh tests/engine.sh` on macOS for offline recording, folder sync, deck loading, FX, YouTube search, and update checks in a temporary home directory.

Run `sh tests/buffering.sh` with FFmpeg installed to check early playback, cue preservation and cached loading using a synthetic, stalled transfer. After building, run `sh tests/decks.sh` to verify startup and manual loading in a temporary library.

Run `sh tests/studio.sh` to exercise two virtual CoreMIDI sources, simultaneous mappings, disconnects and skin validation. After building, run `sh tests/keyboard.sh` in a logged-in Mac session to verify shortcuts in both layouts and search focus with silent local files.

Run `sh tests/stems.sh` to test Standard and High Quality on a synthetic stereo tone across segment boundaries, plus a fixture for the FT tensor layout. The first run needs internet access to download the shared model. Use `SANGUINE_FT_TEST=1 sh tests/stems.sh` to also download and run the FT model. The offline engine suite covers all 16 mute combinations.

Run `sh tests/playlists.sh` for persistence and mixed sources, and `sh tests/tempo.sh` for beat detection and manual corrections.

Additional offline tests include `sh tests/booth.sh` for cue routing and synthetic timecode, `sh tests/fx.sh` for effects, stems and key shifts, `sh tests/catalog.sh` for playlist imports and sampler storage, and `sh tests/library.sh` for marker persistence, smart crates and history. Set `SANGUINE_LIBRARY_UI=1` for the library window test.

Run `sh tests/sections.sh`, `sh tests/mix.sh`, `sh tests/live.sh` and `sh tests/cue_sync.sh` for section timing, automatic transitions, Looper and OSC, and two isolated marker stores. The OSC test uses localhost. Physical routing, lighting equipment and cloud folder replication require separate testing.

The version number glows green when a newer beta is available. Finish your set before clicking the update.

Run `sh tests/ota.sh` in a logged-in Mac session for two consecutive updates, invalid downloads, rollback and relaunch checks. Starting with v0.5.1, updates keep the app folder in place so Dock bookmarks stay valid. The previous process exits before the new one opens. An update **from** v0.5.0 or earlier still uses the old updater. If a duplicate remains in Recents, drag the inactive icon out of the Dock until Remove appears, then release it.

### Fullscreen

After building, run `sh tests/fullscreen.sh` in a logged-in Mac session. The test opens a separate instance with a temporary music library, enters fullscreen twice, and checks the visible selection after clicking Timeline, FX Board, and Scope. It also verifies that the window toolbar returns on exit.

## Updating from v0.2.3

The update checker shipped in v0.2.3 cannot read the feed. Install the [latest release](https://github.com/AWD-tech/sanguine/releases/latest) manually once to restore in-app updates.
