#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export HOME="$work" FFMPEG="$(command -v ffmpeg)"
"$FFMPEG" -v error -f lavfi -i 'sine=frequency=345:duration=45:sample_rate=48000' -ac 2 -c:a aac -b:a 128k -movflags +faststart "$work/test.m4a"
cat > "$work/helper" <<'SCRIPT'
#!/bin/sh
set -eu
while [ "$1" != "-o" ]; do shift; done
file=$(printf '%s\n' "$2" | sed 's/%(ext)s/m4a/')
head -c 175000 "$HOME/test.m4a" > "$file"
touch "$HOME/began"
while [ ! -f "$HOME/finish" ]; do sleep 0.05; done
tail -c +175001 "$HOME/test.m4a" >> "$file"
SCRIPT
chmod +x "$work/helper"
clang -O2 -std=c11 -fobjc-arc -Wno-deprecated-declarations tests/buffering.c csrc/stems.m csrc/mac_app.m csrc/library.m csrc/catalog.m csrc/playlists.m csrc/youtube.m \
    -framework AVFoundation -framework CoreML -framework Accelerate -framework AppKit -framework AudioToolbox -framework CoreAudio -framework CoreServices \
    -framework CoreFoundation -lsqlite3 -o "$work/test"
cd "$work"
./test
