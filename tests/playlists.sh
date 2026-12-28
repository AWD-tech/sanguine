#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
clang -fobjc-arc tests/playlists.m -framework AppKit -o "$work/test"
HOME="$work" "$work/test"
