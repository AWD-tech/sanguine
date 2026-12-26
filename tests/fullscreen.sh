#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/Music" "$work/Downloads" "$work/.cache"
clang -dynamiclib -fobjc-arc -framework AppKit -framework CoreGraphics tests/fullscreen.m -o "$work/test.dylib"
HOME="$work" DYLD_INSERT_LIBRARIES="$work/test.dylib" "${1:-./Sanguine.app}/Contents/MacOS/Sanguine"
