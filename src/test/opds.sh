#!/bin/sh
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT HUP INT TERM
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wno-unused-function -fno-omit-frame-pointer \
    -fsanitize=address,undefined "$ROOT/src/test/opds.c" -o "$WORK/opds"
ASAN_OPTIONS=detect_leaks=1 "$WORK/opds"
