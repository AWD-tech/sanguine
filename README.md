# Sanguine

Native macOS ARM64 DJ console and live soundboard built in **Blood** + CoreAudio C DSP.

## Features
- **Serato DJ Pro Inspired Console**: 2× Retina 60fps C-rasterized RGB waveforms with pixel-font bar numbers, transient markers, beat grids, 8-pad (`2×4`) Hot Cues, direct Auto-Loop (`1/4`–`32`) + selectable Beatjump, phase-compensated LR4 3-band EQ + bipolar Color Filter, and dual-zone 33.3 RPM virtual vinyl platters.
- **Empty decks**: Startup and library scans leave both decks empty until you choose a track.
- **Music Sources**:
  - **YouTube**: Native macOS search with one retry for timeouts, plus URL streaming via `yt-dlp` + `ffmpeg` (focus-safe typing — Spacebar and letters work freely inside all search bars). With FFmpeg installed, compatible transfers can play while buffering. Otherwise the deck waits for the complete file. The deck decoder supports up to 15 minutes per track.
  - **SoFTTSeek Auto-Sync**: Reads `~/Library/Application Support/SoFTTSeek/softtseek.db` and watches SoFTTSeek & Local folders every 2 seconds automatically.
  - **Local Device**: Scans `~/Music`, `~/Downloads`, and supports native macOS file/folder import.
- **Harmonic Smart Mix Engine**: Ranks next tracks by Camelot Wheel (`1A–12B`), direct & half/double-time BPM, and genre compatibility.
- **MyInstants 3D Soundboard**: 8 arcade pads (`F1–F8`) with **POLY** (64 voices) & **MONO** retrigger modes, per-pad volume & mute, live MyInstants browser with audition preview, and Funk Flex Bomb / Airhorn / Siren / Rewind / Scratch / Vine Boom defaults.
- **OTA Beta Updates**: Built-in GitHub OTA updater (`ota/manifest.json` + GitHub Releases) with SHA-256 verification and atomic self-relaunch.

## Build & Install
```bash
blood check && blood test && sh build_app.sh
cp -R ./Sanguine.app /Applications/Sanguine.app
xattr -cr /Applications/Sanguine.app
```

## Regression tests

Run `blood check && blood test` to check the UI and mixing logic. Run `sh tests/engine.sh` on macOS for offline recording, folder sync, deck loading, FX, YouTube search, and update checks in a temporary home directory.

Run `sh tests/buffering.sh` with FFmpeg installed to check early playback, cue preservation and cached loading using a synthetic, stalled transfer. After building, run `sh tests/decks.sh` to verify startup and manual loading in a temporary library.

### Fullscreen

After building, run `sh tests/fullscreen.sh` in a logged-in Mac session. The test opens a separate instance with a temporary music library, enters fullscreen twice, and checks the visible selection after clicking Timeline, FX Board, and Scope. It also verifies that the window toolbar returns on exit.

## Updating from v0.2.3

The update checker shipped in v0.2.3 cannot read the feed. Install the [latest release](https://github.com/AWD-tech/sanguine/releases/latest) manually once to restore in-app updates.

## Push an OTA Beta Update to Testers
```bash
chmod +x scripts/push_ota_beta.sh
./scripts/push_ota_beta.sh 0.2.1 "Release notes here"
```
