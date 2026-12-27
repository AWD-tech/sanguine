#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/Music" "$work/Downloads" "$work/.cache"
python3 - "$work/Music" <<'PY'
import sys, wave
for name in ("a", "b"):
    with wave.open(sys.argv[1]+"/"+name+".wav", "wb") as f:
        f.setparams((2,2,48000,0,"NONE",""))
        f.writeframes(bytes(48000*4*20))
PY
clang -dynamiclib -undefined dynamic_lookup -fobjc-arc -framework AppKit tests/keyboard.m -o "$work/test.dylib"
HOME="$work" DYLD_INSERT_LIBRARIES="$work/test.dylib" "${1:-./Sanguine.app}/Contents/MacOS/Sanguine"
