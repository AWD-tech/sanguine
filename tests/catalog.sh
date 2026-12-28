#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
clang -fobjc-arc -Wno-deprecated-declarations tests/catalog.m -framework AppKit -lsqlite3 -o "$work/test"
HOME="$work" "$work/test"
