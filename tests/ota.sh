#!/bin/sh
# Exercise two upgrades in an isolated, signed, background-only fixture.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
app="$work/Install with spaces/Sanguine.app"
next="$work/Next/Sanguine.app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Helpers" "$work/Next"
clang -std=c11 -fobjc-arc -framework AppKit -Wl,-undefined,dynamic_lookup \
    tests/ota.m csrc/mac_app.m -o "$app/Contents/MacOS/Sanguine"
clang -fobjc-arc -framework Foundation csrc/relaunch.m -o "$app/Contents/Helpers/SanguineRelaunch"
cat >"$app/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>Sanguine</string>
<key>CFBundleIdentifier</key><string>dev.blood.sanguine</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>0.0.1</string>
<key>LSBackgroundOnly</key><true/>
</dict></plist>
PLIST
codesign -fs - --deep "$app"
id=$(stat -f '%d:%i' "$app")
marker="$(dirname "$app")/relaunches"
for version in 0.0.2 0.0.3; do
    ditto "$app" "$next"
    plutil -replace CFBundleShortVersionString -string "$version" "$next/Contents/Info.plist"
    codesign -fs - --deep "$next"
    ditto -ck --keepParent "$next" "$work/$version.zip"
    sha=$(shasum -a 256 "$work/$version.zip" | cut -d' ' -f1)
    rm -f "$marker"
    "$app/Contents/MacOS/Sanguine" "$work/$version.zip" "$version" "$sha"
    test "$(stat -f '%d:%i' "$app")" = "$id"
    codesign --verify --strict --deep "$app"
    diff -qr "$next" "$app"
    for _ in $(seq 1 100); do
        if [ -s "$marker" ]; then break; fi
        sleep 0.1
    done
    sleep 0.3
    test "$(cat "$marker")" = "$version"
    echo "PASS $version preserved the app directory and relaunched once after exit"
done
