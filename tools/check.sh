#!/bin/sh
# One entry point for the local and CI checks.
#   tools/check.sh lint              conflict markers, shell/Python/JS syntax,
#                                    ShellCheck and offline web assets
#   tools/check.sh strict            -Wall -Wextra -Werror syntax checks
#   tools/check.sh test              every src/test/*.sh under ASan and UBSan
#   tools/check.sh package [common|pw4]  cross-build and verify the release zip
#   tools/check.sh fuzz              Clang libFuzzer fileserver parsers
#   tools/check.sh fast              lint + strict + test
# Compiler/linter checks re-run themselves inside tools/in-alpine.sh (Docker or
# Podman) when the host does not have the needed tools.
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"

MODE=${1:-}
TARGET=${2:-}
case "$MODE" in
    lint | strict | test | fuzz | fast) ;;
    package)
        case "$TARGET" in
            "") TARGET=$(cat release-target 2>/dev/null || echo common) ;;
            common | pw4) ;;
            *) echo "usage: tools/check.sh package [common|pw4]" >&2; exit 2 ;;
        esac
        ;;
    *) echo "usage: tools/check.sh lint|strict|test|fuzz|fast|package [common|pw4]" >&2; exit 2 ;;
esac

has() { command -v "$1" >/dev/null 2>&1; }
has_compiler() {
    if [ -n "${CC:-}" ]; then has "$CC"; return; fi
    has cc || has gcc || has clang
}

need_container=false
case "$MODE" in
    lint)
        if ! has shellcheck || ! has node || ! has python3 || ! has git; then need_container=true; fi ;;
    strict)
        if ! has gcc && ! has clang; then need_container=true; fi
        if [ -d src/fileserver ] && ! has python3; then need_container=true; fi ;;
    test)
        if ! has_compiler; then need_container=true; fi ;;
    fuzz)
        if ! has clang || ! has python3; then need_container=true; fi ;;
    package)
        for c in clang ld.lld cmake samu python3 mke2fs debugfs e2fsck zip shasum curl; do
            if ! has "$c"; then need_container=true; break; fi
        done ;;
    fast)
        if ! has shellcheck || ! has node || ! has python3 || ! has git; then need_container=true; fi
        if ! has gcc && ! has clang; then need_container=true; fi
        if ! has_compiler; then need_container=true; fi ;;
esac

if [ "$need_container" = true ] && [ -z "${INKWELL_IN_CONTAINER:-}" ] && [ -x tools/in-alpine.sh ]; then
    if has docker || has podman; then
        container_cc=${CC:-clang}
        exec tools/in-alpine.sh "export INKWELL_IN_CONTAINER=1 CC='$container_cc' FUZZ_SECONDS='${FUZZ_SECONDS:-5}'; tools/check.sh $MODE $TARGET"
    fi
fi

fail() { echo "check: $*" >&2; exit 1; }

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT HUP INT TERM

shell_files() {
    git ls-files > "$WORK/tracked"
}

run_lint() {
    echo "== lint: conflict markers"
    if git grep -nE '^(<<<<<<<|=======|>>>>>>>)( |$)' -- . ':!downloads' ':!out' ':!dist'; then
        fail "merge conflict markers found"
    fi

    echo "== lint: shell syntax"
    shell_files
    while IFS= read -r f; do
        [ -f "$f" ] || continue
        case "$f" in
            *.sh | *.bash) ;;
            *) [ -x "$f" ] || continue ;;
        esac
        first=$(sed -n '1{s/\r$//;p;}' "$f")
        case "$first" in
            '#!/bin/sh'*) sh -n "$f" ;;
            '#!/bin/bash'*) bash -n "$f" ;;
        esac
    done < "$WORK/tracked"

    echo "== lint: shellcheck"
    has shellcheck || fail "shellcheck is required (use Docker or Podman)"
    while IFS= read -r f; do
        [ -f "$f" ] || continue
        case "$f" in
            *.sh | *.bash) ;;
            *) [ -x "$f" ] || continue ;;
        esac
        first=$(sed -n '1{s/\r$//;p;}' "$f")
        case "$first" in
            '#!/bin/sh'* | '#!/bin/bash'*) shellcheck -S warning "$f" ;;
        esac
    done < "$WORK/tracked"

    echo "== lint: python syntax"
    has python3 || fail "python3 is required"
    git ls-files -- '*.py' > "$WORK/python"
    if [ -s "$WORK/python" ]; then
        export PYTHONPYCACHEPREFIX="$WORK/pycache"
        while IFS= read -r f; do
            python3 -m py_compile "$f"
        done < "$WORK/python"
    fi

    echo "== lint: JavaScript syntax"
    has node || fail "node is required (use Docker or Podman)"
    git ls-files -- '*.js' > "$WORK/js"
    while IFS= read -r f; do
        node --check "$f"
    done < "$WORK/js"

    echo "== lint: embedded web assets stay offline"
    web=$(git ls-files -- 'src/fileserver/web')
    if [ -n "$web" ] && git grep -nE 'https?://' -- src/fileserver/web; then
        fail "embedded web assets must not reference external URLs"
    fi
    echo "lint: ok"
}

run_strict() {
    ccs=
    for cc in gcc clang; do
        if has "$cc"; then ccs="$ccs $cc"; fi
    done
    [ -n "$ccs" ] || fail "gcc or clang is required (use Docker or Podman)"
    fileserver_src=$(git ls-files -- 'src/fileserver/*.c')
    if [ -z "$fileserver_src" ]; then
        echo "strict: src/fileserver is not present in this checkout; nothing to compile"
        return 0
    fi
    has python3 || fail "python3 is required"
    python3 src/fileserver/embed.py "$WORK/fileserver-web.c" src/fileserver/web
    WARN="-Wall -Wextra -Werror -Wshadow -Wformat=2 -Wundef -Wstrict-prototypes"
    for cc in $ccs; do
        echo "== strict: $cc fileserver"
        # shellcheck disable=SC2086
        "$cc" -std=gnu11 -O1 $WARN -Isrc/fileserver -fsyntax-only src/fileserver/*.c "$WORK/fileserver-web.c"
        echo "== strict: $cc fileserver_qr"
        # shellcheck disable=SC2086
        "$cc" -std=gnu11 -O1 $WARN -Isrc/fileserver -fsyntax-only src/test/fileserver_qr.c src/fileserver/qr.c
        for tf in src/test/*.c; do
            [ -f "$tf" ] || continue
            echo "== strict: $cc $tf"
            # shellcheck disable=SC2086
            "$cc" -std=gnu11 -O1 $WARN -Wno-unused-function \
                -Ithird_party/stb -Ithird_party/puff -Isrc -Isrc/ui -Isrc/fileserver -Isrc/chat \
                -DFONT_DIR='"\"/tmp/\""' -fsyntax-only "$tf"
        done
    done
    echo "strict: ok"
}

run_test() {
    if [ -z "${CC:-}" ]; then
        for c in cc gcc clang; do
            if has "$c"; then CC=$c; break; fi
        done
    fi
    [ -n "${CC:-}" ] && has "$CC" || fail "compiler ${CC:-<none>} not found (use Docker or Podman)"
    export CC
    export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1:halt_on_error=1:strict_string_checks=1}
    export LSAN_OPTIONS=${LSAN_OPTIONS:-exitcode=23}
    export UBSAN_OPTIONS=${UBSAN_OPTIONS:-halt_on_error=1:print_stacktrace=1}
    found=0
    for t in src/test/*.sh; do
        [ -f "$t" ] || continue
        found=1
        echo "== test: $t"
        sh "$t"
    done
    [ "$found" = 1 ] || fail "no tests found"
    echo "test: ok"
}

run_package() {
    [ -d downloads ] && [ -s downloads/alpine/alpine-minirootfs-3.24.2-armv7.tar.gz ] &&
        [ -s downloads/models/SmolLM2-135M-Instruct-Q4_0.gguf ] || {
        echo "== package: downloads missing, running tools/fetch.sh"
        QUICK_ONLY=1 tools/fetch.sh
    }
    V=${INKWELL_VERSION:-check-$(git rev-parse --short HEAD 2>/dev/null || echo local)}
    echo "== package: $TARGET ($V)"
    tools/release.sh "$V" "$TARGET"
    zip="dist/Inkwell-$V.zip"
    [ -s "$zip" ] || fail "missing $zip"
    python3 - "$zip" "$TARGET" <<'PY'
import sys, zipfile
path, target = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(path) as z:
    bad = z.testzip()
    if bad:
        raise SystemExit(f"corrupt zip entry: {bad}")
    names = set(z.namelist())
    for name in ("linux/alpine.img", "linux/boot.sh", "linux/ownlinux.conf", "linux/timezone"):
        if name not in names:
            raise SystemExit(f"missing {name} in {path}")
    if any(part == "keys" for n in names for part in n.split("/")):
        raise SystemExit(f"keys/ must not be in {path}")
    tz = z.read("linux/timezone").decode("utf-8", "replace").strip()
    if tz != "UTC":
        raise SystemExit(f"timezone must be UTC, got {tz!r}")
    if not any(n.startswith("documents/Inkwell") and n.endswith(".sh") for n in names):
        raise SystemExit("missing the Inkwell documents installer")
    if target == "pw4" and "linux/display.conf.example" not in names:
        raise SystemExit("missing linux/display.conf.example in the pw4 package")
    if target == "common" and "linux/display.conf.example" in names:
        raise SystemExit("common package must not contain linux/display.conf.example")
print(f"package contents ok: {path} ({target})")
PY
    python3 - "$V" <<'PY'
import hashlib, pathlib, sys
v = sys.argv[1]
sums = pathlib.Path("dist/SHA256SUMS").read_text().splitlines()
if not sums:
    raise SystemExit("empty dist/SHA256SUMS")
found = False
for line in sums:
    digest, name = line.split(None, 1)
    name = name.lstrip("*")
    data = pathlib.Path("dist", name).read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise SystemExit(f"bad SHA256SUMS entry for {name}")
    if name == f"Inkwell-{v}.zip":
        found = True
if not found:
    raise SystemExit(f"SHA256SUMS does not cover Inkwell-{v}.zip")
print("package checksum ok")
PY
    echo "package: ok ($TARGET)"
}

run_fuzz() {
    has clang || fail "clang with libFuzzer is required (use Docker or Podman)"
    [ -f src/test/fuzz_fileserver.c ] || fail "missing src/test/fuzz_fileserver.c"
    mkdir -p "$WORK/fuzz-run"
    clang -std=gnu11 -g -O1 -Wall -Wextra -Wno-unused-function -fno-omit-frame-pointer \
        -fsanitize=fuzzer,address,undefined -DFUZZ_LIBFUZZER -Isrc/fileserver \
        -DFS_RUNTIME_DIR="\"$WORK/fuzz-run\"" \
        src/test/fuzz_fileserver.c \
        src/fileserver/util.c src/fileserver/http.c src/fileserver/fsops.c \
        src/fileserver/libscan.c src/fileserver/multipart.c \
        -o "$WORK/fuzz_fileserver"
    echo "== fuzz: fileserver parsers (${FUZZ_SECONDS:-5}s)"
    if ! ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 "$WORK/fuzz_fileserver" \
        -max_total_time="${FUZZ_SECONDS:-5}" -timeout=2 -rss_limit_mb=512 \
        -artifact_prefix="$WORK/" > "$WORK/fuzz.log" 2>&1; then
        tail -n 80 "$WORK/fuzz.log" >&2
        fail "libFuzzer reported a failure"
    fi
    tail -n 3 "$WORK/fuzz.log"
    echo "fuzz: ok"
}

case "$MODE" in
    lint) run_lint ;;
    strict) run_strict ;;
    test) run_test ;;
    fuzz) run_fuzz ;;
    package) run_package ;;
    fast)
        run_lint
        run_strict
        run_test
        echo "fast: ok"
        ;;
esac
