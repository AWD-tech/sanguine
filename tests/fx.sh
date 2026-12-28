#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
clang -O2 -DSANGUINE_TEST_STEM_CACHE -std=c11 -fobjc-arc -Wno-deprecated-declarations tests/fx.c tests/fx_panel.m csrc/stems.m csrc/mac_app.m csrc/library.m csrc/catalog.m csrc/playlists.m csrc/youtube.m \
    -framework AVFoundation -framework CoreML -framework Accelerate -framework AppKit -framework AudioToolbox -framework CoreAudio -framework CoreServices \
    -framework CoreFoundation -lsqlite3 -o "$work/test"
HOME="$work" "$work/test"
