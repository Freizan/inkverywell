#!/bin/sh
# Downloads what the build needs into downloads/: the Alpine armv7
# minirootfs, the pinned package indexes, every runtime and sysroot package
# (checked against the APKINDEX C: checksum), llama.cpp v0.7.0, the shareware
# Doom WAD and Quill's models.
# Safe to run again: anything already there is kept after its checksum is
# verified; a corrupt cached file is removed and fetched again once.
# Usage: tools/fetch.sh [--update-index]
#   --update-index downloads fresh APKINDEX files and updates the pinned
#   SHA256 sums in tools/apkindex.sha256 before fetching the rest.
set -e
cd "$(dirname "$0")/.."
D=downloads
ALPINE=https://dl-cdn.alpinelinux.org/alpine/v3.24
INDEX_SUMS=tools/apkindex.sha256
UPDATE_INDEX=0
case "${1:-}" in
    --update-index) UPDATE_INDEX=1 ;;
    "") ;;
    *) echo "usage: tools/fetch.sh [--update-index]" >&2; exit 2 ;;
esac
# shellcheck source=tools/packages.conf
. tools/packages.conf
mkdir -p "$D/alpine" "$D/alpine-dev" "$D/sysroot" "$D/llama" "$D/doom"

sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print $1}'
    else
        shasum -a 256 "$1" | awk '{print $1}'
    fi
}
sha256_ok() { # file expected
    [ -z "$2" ] && return 0
    if command -v sha256sum >/dev/null 2>&1; then
        printf '%s  %s\n' "$2" "$1" | sha256sum -c >/dev/null 2>&1
    else
        printf '%s  %s\n' "$2" "$1" | shasum -a 256 -c >/dev/null 2>&1
    fi
}

fetch_file() { # url file [sha256]
    url=$1
    file=$2
    sum=${3:-}
    if [ -s "$file" ] && sha256_ok "$file" "$sum"; then
        return 0
    fi
    if [ -s "$file" ] && [ -n "$sum" ]; then
        echo "Checksum mismatch for $file, removing it" >&2
        rm -f "$file"
    fi
    for attempt in 1 2; do
        echo "fetching $url"
        rm -f "$file.part"
        curl -fL --retry 3 -o "$file.part" "$url"
        if [ -z "$sum" ] || sha256_ok "$file.part" "$sum"; then
            mv "$file.part" "$file"
            return 0
        fi
        echo "Checksum mismatch for $file (attempt $attempt)" >&2
        rm -f "$file.part"
    done
    echo "Could not fetch $file with a valid checksum" >&2
    return 1
}

update_index() {
    : > "$INDEX_SUMS.new"
    for repo in main community; do
        echo "fetching $ALPINE/$repo/armv7/APKINDEX.tar.gz"
        rm -f "$D/APKINDEX.$repo.tar.gz.part" "$D/APKINDEX.$repo.new"
        curl -fL --retry 3 -o "$D/APKINDEX.$repo.tar.gz.part" "$ALPINE/$repo/armv7/APKINDEX.tar.gz"
        tar -xzOf "$D/APKINDEX.$repo.tar.gz.part" APKINDEX > "$D/APKINDEX.$repo.new"
        mv "$D/APKINDEX.$repo.new" "$D/APKINDEX.$repo"
        rm -f "$D/APKINDEX.$repo.tar.gz.part"
        printf '%s  APKINDEX.%s\n' "$(sha256_of "$D/APKINDEX.$repo")" "$repo" >> "$INDEX_SUMS.new"
    done
    mv "$INDEX_SUMS.new" "$INDEX_SUMS"
    echo "updated $INDEX_SUMS"
}

pinned_sum() {
    awk -v n="$1" '$2 == n { print $1; found = 1 } END { if (!found) exit 1 }' "$INDEX_SUMS"
}

ensure_index() { # repo
    repo=$1
    name="APKINDEX.$repo"
    if [ ! -f "$INDEX_SUMS" ]; then
        echo "missing $INDEX_SUMS; run tools/fetch.sh --update-index" >&2
        return 1
    fi
    want=$(pinned_sum "$name") || {
        echo "no pinned checksum for $name in $INDEX_SUMS; run tools/fetch.sh --update-index" >&2
        return 1
    }
    if [ -s "$D/$name" ] && sha256_ok "$D/$name" "$want"; then
        return 0
    fi
    [ -s "$D/$name" ] && echo "Checksum mismatch for $D/$name, removing it" >&2
    rm -f "$D/$name"
    for attempt in 1 2; do
        echo "fetching $ALPINE/$repo/armv7/APKINDEX.tar.gz"
        rm -f "$D/$name.tar.gz.part" "$D/$name.part"
        curl -fL --retry 3 -o "$D/$name.tar.gz.part" "$ALPINE/$repo/armv7/APKINDEX.tar.gz"
        if tar -xzOf "$D/$name.tar.gz.part" APKINDEX > "$D/$name.part" 2>/dev/null &&
            sha256_ok "$D/$name.part" "$want"; then
            mv "$D/$name.part" "$D/$name"
            rm -f "$D/$name.tar.gz.part"
            return 0
        fi
        echo "APKINDEX.$repo checksum mismatch (attempt $attempt)" >&2
        rm -f "$D/$name.tar.gz.part" "$D/$name.part"
    done
    echo "Could not fetch $name with the pinned checksum; run tools/fetch.sh --update-index to refresh $INDEX_SUMS" >&2
    return 1
}

# APKINDEX C: is the SHA1 of the compressed control member of an APK v2
# package. Accept a whole-file SHA1 too, which keeps synthetic fixtures easy.
verify_apk() { # file C:checksum
    python3 - "$1" "$2" <<'PY'
import base64, hashlib, pathlib, sys, zlib
path, ck = sys.argv[1], sys.argv[2]
if ck.startswith('C:'):
    ck = ck[2:]
if not ck.startswith('Q1'):
    raise SystemExit(f"unsupported apk checksum {ck}")
try:
    want = base64.b64decode(ck[2:], validate=True)
except Exception:
    raise SystemExit(1)
data = pathlib.Path(path).read_bytes()
if hashlib.sha1(data).digest() == want:
    raise SystemExit(0)
pos = 0
while pos < len(data):
    d = zlib.decompressobj(16 + zlib.MAX_WBITS)
    try:
        d.decompress(data[pos:])
    except zlib.error:
        break
    used = len(data) - pos - len(d.unused_data)
    if used <= 0:
        break
    if hashlib.sha1(data[pos:pos + used]).digest() == want:
        raise SystemExit(0)
    pos += used
raise SystemExit(1)
PY
}

fetch_apk() { # target-dir repo/pkg-ver C:checksum
    dir=$1
    rp=$2
    ck=$3
    p=${rp#*/}
    repo=${rp%%/*}
    file="$dir/$p.apk"
    url="$ALPINE/$repo/armv7/$p.apk"
    if [ -s "$file" ] && verify_apk "$file" "$ck"; then
        return 0
    fi
    if [ -s "$file" ]; then
        echo "Checksum mismatch for $file, removing it" >&2
        rm -f "$file"
    fi
    for attempt in 1 2; do
        echo "fetching $url"
        rm -f "$file.part"
        curl -fL --retry 3 -o "$file.part" "$url"
        if verify_apk "$file.part" "$ck"; then
            mv "$file.part" "$file"
            return 0
        fi
        echo "Checksum mismatch for $file (attempt $attempt)" >&2
        rm -f "$file.part"
    done
    echo "Could not fetch $file with a valid checksum" >&2
    return 1
}

if [ "$UPDATE_INDEX" = 1 ]; then
    update_index
fi
ensure_index main
ensure_index community

# The sysroot tools/kcc and tools/kcross compile against: musl, the kernel
# headers, compiler-rt, libc++ and libunwind, all from Alpine's armv7 builds.
SYSROOT_PKGS="musl musl-dev linux-headers compiler-rt libc++ libc++-dev libc++-static llvm-libunwind-dev llvm-libunwind-static"
TAB=$(printf '\t')
python3 tools/apkdeps.py --exact --with-checksum "$D/APKINDEX.main,$D/APKINDEX.community" $SYSROOT_PKGS \
    > "$D/sysroot-pkgs.tsv"
while IFS="$TAB" read -r rp ck; do
    [ -n "$rp" ] || continue
    fetch_apk "$D/alpine-dev" "$rp" "$ck"
done < "$D/sysroot-pkgs.tsv"
if [ ! -f "$D/sysroot/usr/lib/libc.a" ]; then
    while IFS="$TAB" read -r rp ck; do
        [ -n "$rp" ] || continue
        p=${rp#*/}
        tar -xzf "$D/alpine-dev/$p.apk" -C "$D/sysroot" \
            --exclude '.SIGN*' --exclude '.PKGINFO' --exclude '.pre-*' --exclude '.post-*' --exclude '.trigger' 2>/dev/null
    done < "$D/sysroot-pkgs.tsv"
fi

# Every runtime package and its dependencies, so build-rootfs.sh never
# needs to fetch anything during a build.
python3 tools/apkdeps.py --with-checksum "$D/APKINDEX.main,$D/APKINDEX.community" $PKGS > "$D/runtime-pkgs.tsv"
while IFS="$TAB" read -r rp ck; do
    [ -n "$rp" ] || continue
    fetch_apk "$D/alpine" "$rp" "$ck"
done < "$D/runtime-pkgs.tsv"

fetch_file "$ALPINE/releases/armv7/alpine-minirootfs-3.24.2-armv7.tar.gz" \
    "$D/alpine/alpine-minirootfs-3.24.2-armv7.tar.gz" \
    5552f1ef2398cee46ef2cf733f8f1258f39a77ad065dfd47282fc0df9fe1976c

fetch_file https://github.com/ggml-org/llama.cpp/archive/refs/tags/v0.7.0.tar.gz \
    "$D/llama/src.tar.gz" 55d67acf3ad2ad747a9bbeb75f9f0e173dbcc0d1753a471038a90c819421c5e1
[ -d "$D/llama/llama.cpp-0.7.0" ] || tar -xzf "$D/llama/src.tar.gz" -C "$D/llama"

# id Software's shareware episode, which may be shared unchanged. Debian
# packages the original file.
WADSUM=1d7d43be501e67d927e415e0b8f3e29c3bf33075e859721816f652a526cac771
if [ -s "$D/doom/doom1.wad" ] && ! sha256_ok "$D/doom/doom1.wad" "$WADSUM"; then
    echo "Checksum mismatch for $D/doom/doom1.wad, removing it" >&2
    rm -f "$D/doom/doom1.wad"
fi
if [ ! -s "$D/doom/doom1.wad" ]; then
    fetch_file http://deb.debian.org/debian/pool/non-free/d/doom-wad-shareware/doom-wad-shareware_1.9.fixed-5_all.deb \
        "$D/doom/wad.deb"
    (cd "$D/doom" && ar x wad.deb data.tar.xz && tar -xJOf data.tar.xz ./usr/share/games/doom/doom1.wad > doom1.wad && rm wad.deb data.tar.xz)
fi
sha256_ok "$D/doom/doom1.wad" "$WADSUM" || {
    echo "Checksum mismatch for $D/doom/doom1.wad" >&2
    exit 1
}

tools/get-models.sh
echo "downloads are ready"
