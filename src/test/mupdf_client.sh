#!/bin/sh
# Builds mupdf_client.h against a stub mutool and checks command replies,
# error handling, crash/restart replay and shutdown.
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT HUP INT TERM
cat > "$WORK/mutool" <<'EOF'
#!/bin/sh
while IFS= read -r line; do
    case "$line" in
        open*) printf 'ok\t3\t1\tBook\tAuthor\n' ;;
        layout*) printf 'ok\t4\n' ;;
        bounds*) printf 'ok\t100\t200\n' ;;
        render*) printf 'ok\t10\t20\n' ;;
        text*) printf 'ok\tsome words\n' ;;
        words*) printf 'w\t0\t0\t0\t10\t10\thi\n'; printf 'ok\n' ;;
        die*) exit 1 ;;
        *) printf 'err\tunknown\n' ;;
    esac
done
EOF
chmod +x "$WORK/mutool"
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-unused-function -fno-omit-frame-pointer \
    -fsanitize=address,undefined -I"$ROOT/src/ui" \
    -DMUPDF_BIN="\"$WORK/mutool\"" -DMUPDF_RENDER_JS="\"/render.js\"" \
    "$ROOT/src/test/mupdf_client.c" -lutil -o "$WORK/mupdf_client"
ASAN_OPTIONS=detect_leaks=1 "$WORK/mupdf_client"
