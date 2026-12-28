#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
python3 - "$work/beat.wav" <<'PY'
import array,math,sys,wave
a=array.array('h',[0])*(48000*20)
for b in range(44):
    n=round(48000*b*60/135)
    for j in range(1200):
        a[n+j]=round(24000*math.sin(j*.12)*math.exp(-j/180))
with wave.open(sys.argv[1],"wb") as f:
    f.setparams((1,2,48000,0,"NONE",""))
    f.writeframes(a.tobytes())
PY
clang -O1 -std=c11 -fobjc-arc -Wno-deprecated-declarations tests/tempo.c tests/tempo.m csrc/stems.m csrc/mac_app.m csrc/catalog.m csrc/playlists.m csrc/youtube.m \
    -framework AVFoundation -framework CoreML -framework Accelerate -framework AppKit -framework AudioToolbox -framework CoreAudio -framework CoreServices \
    -framework CoreFoundation -lsqlite3 -o "$work/test"
HOME="$work" "$work/test" "$work/beat.wav"
