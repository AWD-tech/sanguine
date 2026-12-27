#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
clang -std=c11 -fobjc-arc -Wno-deprecated-declarations tests/engine.c tests/youtube.m csrc/stems.m csrc/mac_app.m csrc/youtube.m \
    -framework CoreML -framework Accelerate -framework AppKit -framework AudioToolbox -framework CoreAudio -framework CoreServices \
    -framework CoreFoundation -lsqlite3 -o "$work/test"
HOME="$work" "$work/test"
