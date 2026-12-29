#!/bin/sh
set -eu

export PATH="$HOME/.blood/bin:$PATH"
export MACOSX_DEPLOYMENT_TARGET="12.0"

echo "Building Sanguine universal M-series (arm64, macOS 12.0+) native binary..."

blood build blood_dj.main --release --target arm64-apple-macosx12.0 -o ./blood-dj

APP_DIR="./Sanguine.app"
rm -rf "$APP_DIR"
mkdir -p "$APP_DIR/Contents/MacOS" "$APP_DIR/Contents/Resources" "$APP_DIR/Contents/Helpers"

clang -arch arm64 -O2 -fobjc-arc -framework Foundation csrc/relaunch.m -o "$APP_DIR/Contents/Helpers/SanguineRelaunch"
cp ./blood-dj "$APP_DIR/Contents/MacOS/Sanguine"
cp assets/MusicSelection.js assets/Demucs-LICENSE.txt "$APP_DIR/Contents/Resources/"
chmod +x "$APP_DIR/Contents/MacOS/Sanguine"
if [ -f ./assets/AppIcon.icns ]; then
    cp ./assets/AppIcon.icns "$APP_DIR/Contents/Resources/AppIcon.icns"
fi
if [ -x "$HOME/.local/bin/yt-dlp" ]; then
    cp "$HOME/.local/bin/yt-dlp" "$APP_DIR/Contents/Helpers/yt-dlp"
    chmod +x "$APP_DIR/Contents/Helpers/yt-dlp"
fi

cat > "$APP_DIR/Contents/Info.plist" << 'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key>
    <string>en</string>
    <key>CFBundleDisplayName</key>
    <string>Sanguine</string>
    <key>CFBundleExecutable</key>
    <string>Sanguine</string>
    <key>CFBundleIconFile</key>
    <string>AppIcon</string>
    <key>CFBundleIdentifier</key>
    <string>dev.blood.sanguine</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>Sanguine</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>0.7.1</string>
    <key>CFBundleVersion</key>
    <string>19</string>
    <key>LSArchitecturePriority</key>
    <array>
        <string>arm64</string>
    </array>
    <key>LSMinimumSystemVersion</key>
    <string>12.0</string>
    <key>NSHighResolutionCapable</key>
    <true/>
    <key>NSAppleEventsUsageDescription</key>
    <string>Import selected tracks and their local file locations from Music when you click From Music.</string>
    <key>NSMicrophoneUsageDescription</key>
    <string>Sanguine uses audio devices for live DJ playback and recording.</string>
</dict>
</plist>
EOF

xattr -cr "$APP_DIR" 2>/dev/null || true
if [ -x "$APP_DIR/Contents/Helpers/yt-dlp" ]; then
    codesign --force --sign - "$APP_DIR/Contents/Helpers/yt-dlp"
fi
codesign --force --sign - "$APP_DIR/Contents/Helpers/SanguineRelaunch"
codesign --force --deep --sign - "$APP_DIR"
codesign --verify --deep --strict "$APP_DIR"

echo "Built and signed $APP_DIR (arm64, macOS 12.0+) successfully!"
