#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
clang -std=c11 -fobjc-arc -Wno-deprecated-declarations tests/cue_sync.m -framework AppKit -lsqlite3 -Wl,-undefined,dynamic_lookup -o "$work/test"
HOME="$work" "$work/test"
