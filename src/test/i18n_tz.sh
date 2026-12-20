#!/bin/sh
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT HUP INT TERM
mkdir -p "$WORK/etc/own"
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wno-unused-function -Wno-unused-variable -fno-omit-frame-pointer \
    -fsanitize=address,undefined -I"$ROOT/third_party/stb" \
    -DLANG_USER_FILE="\"$WORK/lang\"" -DLANG_SYS_FILE="\"$WORK/syslang\"" \
    -DZONEINFO_DIR="\"$WORK/zoneinfo\"" -DZONE_TAB="\"$WORK/zone1970.tab\"" \
    -DTZ_USER_FILE="\"$WORK/timezone\"" -DTZ_SYS_FILE="\"$WORK/sys-timezone\"" \
    -DLOCALTIME_FILE="\"$WORK/localtime\"" \
    "$ROOT/src/test/i18n_tz.c" -lm -lcrypt -o "$WORK/i18n_tz"
ASAN_OPTIONS=detect_leaks=1 "$WORK/i18n_tz" "$WORK"
