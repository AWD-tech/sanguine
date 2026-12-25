#!/bin/sh
set -eu

# Sanguine One-Command OTA Beta Publisher
# Usage: ./scripts/push_ota_beta.sh 0.2.1 "Fix X, add Y"

if [ $# -lt 1 ]; then
    echo "Usage: $0 <version> [release-notes]"
    exit 1
fi

VER="$1"
NOTES="${2:-Sanguine beta update v$VER}"
REPO="${SANGUINE_REPO:-AWD-tech/sanguine}"
export PATH="$HOME/.blood/bin:$PATH"

echo "==> Bumping version to $VER..."
python3 - "$VER" << 'PY'
import re, sys
ver = sys.argv[1]
for path, pat, repl in [
    ("csrc/dj_engine.c", r'#define DJ_APP_VERSION "[^"]+"', f'#define DJ_APP_VERSION "{ver}"'),
    ("build_app.sh", r'<key>CFBundleShortVersionString</key>\n    <string>[^<]+</string>', f'<key>CFBundleShortVersionString</key>\n    <string>{ver}</string>'),
    ("state.blood", r'pub app_version: str = "[^"]+"', f'pub app_version: str = "{ver}"'),
]:
    with open(path, "r") as f:
        s = f.read()
    s2, n = re.subn(pat, repl, s, count=1)
    if n == 0:
        raise SystemExit(f"Failed to bump version in {path}")
    with open(path, "w") as f:
        f.write(s2)
PY

echo "==> Checking, testing & building Sanguine.app v$VER..."
blood check
blood test
sh build_app.sh

mkdir -p dist
ZIP_PATH="dist/Sanguine-macOS-arm64.zip"
rm -f "$ZIP_PATH"
ditto -c -k --sequesterRsrc --keepParent ./Sanguine.app "$ZIP_PATH"
SHA256=$(shasum -a 256 "$ZIP_PATH" | awk '{print $1}')
echo "==> Packaged $ZIP_PATH (sha256=$SHA256)"

python3 - "$VER" "$REPO" "$SHA256" "$NOTES" << 'PY'
import json, sys
ver, repo, sha, notes = sys.argv[1:5]
manifest = {
    "version": ver,
    "url": f"https://github.com/{repo}/releases/download/v{ver}/Sanguine-macOS-arm64.zip",
    "sha256": sha,
    "notes": notes,
}
with open("ota/manifest.json", "w") as f:
    json.dump(manifest, f, indent=2)
    f.write("\n")
PY

echo "==> Committing & pushing OTA manifest to GitHub..."
git add csrc/dj_engine.c build_app.sh state.blood ota/manifest.json
git commit -m "release: Sanguine v$VER beta" || true
git push origin main

echo "==> Publishing GitHub Release v$VER for beta testers..."
if gh release view "v$VER" --repo "$REPO" >/dev/null 2>&1; then
    gh release upload "v$VER" "$ZIP_PATH" --clobber --repo "$REPO"
else
    gh release create "v$VER" "$ZIP_PATH" --repo "$REPO" --title "Sanguine v$VER (Beta)" --notes "$NOTES" --prerelease
fi

echo "==> OTA v$VER is LIVE! Beta testers will see ↑ v$VER automatically in Sanguine."
