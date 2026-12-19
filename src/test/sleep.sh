#!/bin/sh
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT HUP INT TERM
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wno-unused-function -Wno-unused-variable -fno-omit-frame-pointer \
    -fsanitize=address,undefined -I"$ROOT/third_party/stb" -DFONT_DIR="\"$ROOT/fonts/\"" \
    "$ROOT/src/test/sleep.c" -lm -o "$WORK/sleep"
mkdir "$WORK/files"
ASAN_OPTIONS=detect_leaks=1 "$WORK/sleep" "$WORK/files"
