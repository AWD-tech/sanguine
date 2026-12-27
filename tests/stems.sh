#!/bin/sh
# Uses the same verified model cache as the app. First use downloads 79 MB.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
clang -O2 -fobjc-arc tests/stems.c csrc/stems.m -framework CoreML -framework Accelerate -framework Foundation -o "$work/test"
"$work/test"
