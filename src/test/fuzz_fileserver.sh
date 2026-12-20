#!/bin/sh
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT HUP INT TERM
mkdir -p "$WORK/run"
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-unused-function -fno-omit-frame-pointer \
    -fsanitize=address,undefined -I"$ROOT/src/fileserver" -DFS_RUNTIME_DIR="\"$WORK/run\"" \
    "$ROOT/src/test/fuzz_fileserver.c" \
    "$ROOT/src/fileserver/util.c" "$ROOT/src/fileserver/http.c" \
    "$ROOT/src/fileserver/fsops.c" "$ROOT/src/fileserver/libscan.c" \
    "$ROOT/src/fileserver/multipart.c" -o "$WORK/fuzz_fileserver"
ASAN_OPTIONS=detect_leaks=1 "$WORK/fuzz_fileserver"
