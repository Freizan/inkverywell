#!/bin/sh
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT HUP INT TERM
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-unused-function -fno-omit-frame-pointer \
    -fsanitize=address,undefined -I"$ROOT/src/chat" \
    "$ROOT/src/test/quill_proto.c" -o "$WORK/quill_proto"
ASAN_OPTIONS=detect_leaks=1 "$WORK/quill_proto"
