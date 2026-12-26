#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
clang -std=c11 -fobjc-arc -Wno-deprecated-declarations tests/engine.c csrc/mac_app.m \
    -framework AppKit -framework AudioToolbox -framework CoreAudio -framework CoreServices \
    -framework CoreFoundation -lsqlite3 -o "$work/test"
HOME="$work" "$work/test"
