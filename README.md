# Sanguine

Native macOS ARM64 DJ console and live soundboard built in **Blood** + CoreAudio C DSP.

## Features
- **Serato DJ Pro Inspired Console**: 2× Retina 60fps C-rasterized RGB waveforms with pixel-font bar numbers, transient markers, beat grids, 8-pad (`2×4`) Hot Cues, direct Auto-Loop (`1/4`–`32`) + selectable Beatjump, phase-compensated LR4 3-band EQ + bipolar Color Filter, and dual-zone 33.3 RPM virtual vinyl platters.
- **Empty decks**: Startup and library scans leave all four decks empty until you choose a track.
- **Music Sources**:
  - **YouTube**: Native macOS search with one retry for timeouts, plus URL streaming via `yt-dlp` + `ffmpeg` (focus-safe typing — Spacebar and letters work freely inside all search bars). With FFmpeg installed, compatible transfers can play while buffering. Otherwise the deck waits for the complete file. The deck decoder supports up to 15 minutes per track.
  - **SoFTTSeek Auto-Sync**: Reads `~/Library/Application Support/SoFTTSeek/softtseek.db` and watches SoFTTSeek & Local folders every 2 seconds automatically.
  - **Local Device**: Scans `~/Music`, `~/Downloads`, and supports native macOS file/folder import.
- **Harmonic Smart Mix Engine**: Ranks next tracks by Camelot Wheel (`1A–12B`), direct & half/double-time BPM, and genre compatibility.
- **MyInstants 3D Soundboard**: 32 slots across four banks of eight pads (`Z X C V B N M ,` in Standard, `F1–F8` in Classic) with **POLY** (64 voices) & **MONO** retrigger modes, per-pad volume & mute, live MyInstants browser with audition preview, and Funk Flex Bomb / Airhorn / Siren / Rewind / Scratch / Vine Boom defaults.
- **OTA Beta Updates**: Built-in GitHub OTA updater (`ota/manifest.json` + GitHub Releases) with SHA-256 verification and atomic self-relaunch.

## Playing a set

- Select **1 + 2** or **3 + 4** to bring a pair into view. The track buttons across the top play or pause individual decks. **Both** controls the visible pair in a single audio callback. MIDI mappings for numbered decks keep their physical assignments. The crossfader mixes 1 and 3 against 2 and 4.
- Use **Sync** to follow a playing deck. A playing partner in the same pair takes priority. Pitch changes on the leader also adjust its followers.
- Open **Studio → Cue** to choose stereo master, a DJ splitter or separate output pairs. Press **CUE** beside a track in the top strip for pre-fader monitoring. The transport cue button below the turntable still jumps to a cue point. See the [booth setup and testing guide](docs/BOOTH.md) for players, mixers, MIDI feedback and relative vinyl control.
- Open **FX + Key** for echo, delay, reverb or flanger. Each deck can run one effect, applied to the full mix or a prepared stem. Choose the beat interval for timed effects. Key Shift spans ±12 semitones. Key Sync targets the reference deck’s Camelot number and preserves major or minor mode. Vinyl speed takes priority during timecode control.
- Click **A**, **B**, **C** or **D** next to Pads. In FX Board, select a target pad and choose **File → Pad** to assign local audio. Each bank has separate volume and mute controls. Switching banks lets triggered sounds finish. Sanguine saves successful sample assignments in Application Support.

## Crates, sets and playlists

**Crates + Sets** opens editable smart crates and set history. Combine title, artist, genre, tempo range, key and source rules using all or any. Filters use the available track metadata. The app saves hot cues, main cue, grid edits and loop slots for local tracks. A set starts when the app launches or you choose New Set. History records one entry per load in each set after one second of audible master output. Headphone previews stay out of the history. Search the tracklist or export CSV.

**Playlists** imports Apple Music XML, CSV, tab-separated text and M3U/M3U8 files up to 32 MB. For service exports, use title and artist columns or a local file path. Sanguine matches unambiguous library entries. Use **Link local file** if a match is missing. **From Music** reads selected tracks in the Mac Music app with Automation permission. The playlist panel uses readable local files. Subscription audio from Apple Music, Spotify, TIDAL, SoundCloud and Beatport requires licensed provider playback integrations, which are unavailable in this build. The separate Spotify Sync tab uses existing local matches and YouTube search.

## Stems

Load a track and select **Stems → Prepare Stems** on any deck. Preparation runs in the background, one deck at a time. Prepare before a live mix. Once ready, tap **Vocal**, **Melody**, **Bass** or **Drums** to mute or restore each part. An × marks a muted part. **Acapella** isolates vocals, **Inst** removes them and **All** restores the original audio. Changing back to Hot Cues keeps the mix. A dot beside Stems shows that a part is muted. Studio → Hardware lets you learn the same actions on MIDI pads.

On macOS 13 or later, the first use downloads a checksum-verified 79 MB [HTDemucs model](https://github.com/john-rocky/CoreML-Models/releases/tag/demucs-v1) into the local cache. Processing stays on the Mac. The model is cached between sessions. Enable automatic local preparation in FX + Key to analyze new loads. Sanguine reuses saved local stems even with automatic preparation off. The cache holds up to 2 GiB and reserves 1 GiB of free storage. Duplicated decks share audio with independent mutes. The waveforms reflect the audible parts. This beta limits stem preparation to fully loaded tracks up to eight minutes to bound memory use. Melody includes all remaining instruments. Separation may leave some bleed.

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

## Build & Install
```bash
blood check && blood test && sh build_app.sh
cp -R ./Sanguine.app /Applications/Sanguine.app
xattr -cr /Applications/Sanguine.app
```

## Regression tests

Run `blood check && blood test` to check the UI and mixing logic. Run `sh tests/engine.sh` on macOS for offline recording, folder sync, deck loading, FX, YouTube search, and update checks in a temporary home directory.

Run `sh tests/buffering.sh` with FFmpeg installed to check early playback, cue preservation and cached loading using a synthetic, stalled transfer. After building, run `sh tests/decks.sh` to verify startup and manual loading in a temporary library.

Run `sh tests/studio.sh` to exercise two virtual CoreMIDI sources, simultaneous mappings, disconnects and skin validation. After building, run `sh tests/keyboard.sh` in a logged-in Mac session to verify shortcuts in both layouts and search focus with silent local files.

Run `sh tests/stems.sh` to test the actual Core ML model on a synthetic stereo tone across segment boundaries. The first run needs internet access to download the model. The offline engine suite covers all 16 mute combinations.

Additional offline tests include `sh tests/booth.sh` for cue routing and synthetic timecode, `sh tests/fx.sh` for effects, stems and key shifts, `sh tests/catalog.sh` for playlist imports and sampler storage, and `sh tests/library.sh` for marker persistence, smart crates and history. Set `SANGUINE_LIBRARY_UI=1` for the library window test.

Run `sh tests/ota.sh` in a logged-in Mac session for two consecutive updates, invalid downloads, rollback and relaunch checks. Starting with v0.5.1, updates keep the app folder in place so Dock bookmarks stay valid. The previous process exits before the new one opens. An update **from** v0.5.0 or earlier still uses the old updater. If a duplicate remains in Recents, drag the inactive icon out of the Dock until Remove appears, then release it.

### Fullscreen

After building, run `sh tests/fullscreen.sh` in a logged-in Mac session. The test opens a separate instance with a temporary music library, enters fullscreen twice, and checks the visible selection after clicking Timeline, FX Board, and Scope. It also verifies that the window toolbar returns on exit.

## Updating from v0.2.3

The update checker shipped in v0.2.3 cannot read the feed. Install the [latest release](https://github.com/AWD-tech/sanguine/releases/latest) manually once to restore in-app updates.

## Push an OTA Beta Update to Testers
```bash
chmod +x scripts/push_ota_beta.sh
./scripts/push_ota_beta.sh 0.2.1 "Release notes here"
```
