#!/bin/sh
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
WORK=$(mktemp -d)
trap 'rm -f "$WORK/turn"; rmdir "$WORK"' EXIT HUP INT TERM
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wno-unused-function -Wno-unused-variable -fno-omit-frame-pointer \
    -fsanitize=address,undefined -I"$ROOT/third_party/stb" \
    "$ROOT/src/test/turn.c" -lm -o "$WORK/turn"
ASAN_OPTIONS=detect_leaks=1 "$WORK/turn"
