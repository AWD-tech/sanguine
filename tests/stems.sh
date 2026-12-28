#!/bin/sh
# Uses the same verified model cache as the app. First use downloads 79 MB.
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
clang -O2 -fobjc-arc tests/stems_adapter.m -framework CoreML -framework Accelerate -framework Foundation -o "$work/adapter"
"$work/adapter"
# Set SANGUINE_FT_TEST=1 on macOS 15+ to also download and run the 411 MB specialist model.
clang -O2 -fobjc-arc tests/stems.c csrc/stems.m -framework CoreML -framework Accelerate -framework Foundation -o "$work/test"
"$work/test"
