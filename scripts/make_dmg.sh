#!/bin/sh
set -eu

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT_DIR"

sh build_app.sh

mkdir -p dist
STAGE_DIR="$(mktemp -d)"
trap 'rm -rf "$STAGE_DIR"' EXIT
VERSION="$(plutil -extract CFBundleShortVersionString raw Sanguine.app/Contents/Info.plist)"
DMG_OUT="$ROOT_DIR/dist/Sanguine-macOS-M-Series.dmg"


cp -R "$ROOT_DIR/Sanguine.app" "$STAGE_DIR/Sanguine.app"
ln -s /Applications "$STAGE_DIR/Applications"

cat > "$STAGE_DIR/BETA INSTALL NOTE.txt" << EOF
Sanguine DJ v$VERSION (Apple Silicon M1 / M2 / M3 / M4 / M5 · macOS 12.0+)

INSTALL:
1. Drag Sanguine.app onto the Applications folder icon.
2. First launch (unsigned beta build):
   - Control-click (right-click) Sanguine.app in Applications -> click Open -> click Open.
   - On macOS Sequoia / Tahoe if macOS still blocks it: open System Settings -> Privacy & Security -> scroll down and click "Open Anyway" next to Sanguine.
   - Or run in Terminal: xattr -cr /Applications/Sanguine.app
EOF

hdiutil create \
    -volname "Sanguine" \
    -srcfolder "$STAGE_DIR" \
    -ov \
    -format UDZO \
    -imagekey zlib-level=9 \
    "$DMG_OUT"

hdiutil verify "$DMG_OUT"

cp "$DMG_OUT" "$HOME/Downloads/Sanguine-v$VERSION.dmg"
shasum -a 256 "$HOME/Downloads/Sanguine-v$VERSION.dmg"
ls -lh "$DMG_OUT" "$HOME/Downloads/Sanguine-v$VERSION.dmg"
