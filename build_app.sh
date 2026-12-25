#!/bin/sh
set -eu

export PATH="$HOME/.blood/bin:$PATH"

echo "Building Sanguine native macOS ARM64 binary..."

blood build blood_dj.main --release -o ./blood-dj

APP_DIR="./Sanguine.app"
rm -rf "$APP_DIR"
mkdir -p "$APP_DIR/Contents/MacOS" "$APP_DIR/Contents/Resources"

cp ./blood-dj "$APP_DIR/Contents/MacOS/Sanguine"
chmod +x "$APP_DIR/Contents/MacOS/Sanguine"
if [ -f ./assets/AppIcon.icns ]; then
    cp ./assets/AppIcon.icns "$APP_DIR/Contents/Resources/AppIcon.icns"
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
    <string>0.2.1</string>
    <key>CFBundleVersion</key>
    <string>3</string>
    <key>LSMinimumSystemVersion</key>
    <string>15.0</string>
    <key>NSHighResolutionCapable</key>
    <true/>
    <key>NSMicrophoneUsageDescription</key>
    <string>Sanguine uses audio devices for live DJ playback and recording.</string>
</dict>
</plist>
EOF

echo "Built $APP_DIR successfully!"
