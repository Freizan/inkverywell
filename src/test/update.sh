#!/bin/sh
# Runs inkwell-update against a fake GitHub release list with file:// assets,
# and checks which release it picks for each version and edition, that it
# stages only a download that matches SHA256SUMS, and that it never touches
# the running alpine.img.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT HUP INT TERM
U=$W/us/linux
mkdir -p "$W/bin" "$W/etc" "$W/dl" "$U"
sed -e "s|/mnt/us|$W/us|g" -e "s|/etc/own|$W/etc|g" \
    -e "s|^RELEASES=.*|RELEASES=file://$W/releases.json|" \
    "$ROOT/src/rootfs/usr/local/bin/inkwell-update" > "$W/inkwell-update"
printf '#!/bin/sh\necho "Filesystem 1024-blocks Used Available Capacity Mounted"\necho "/dev/x 9 9 ${FREE_KB:-9999999} 1%% /"\n' > "$W/bin/df"
chmod +x "$W/bin/df"
PATH="$W/bin:$PATH"; export PATH

# A release zip as tools/release.sh lays it out. $2 is the boot.sh in it.
make_zip() {
    rm -rf "$W/z" && mkdir -p "$W/z/linux" "$W/z/documents"
    echo "image $1" > "$W/z/linux/alpine.img"
    printf '%s\n' "$2" > "$W/z/linux/boot.sh"
    echo "rollback script" > "$W/z/documents/Inkwell - roll back.sh"
    (cd "$W/z" && python3 -m zipfile -c "$W/dl/Inkwell-$1.zip" linux documents)
}
sums() { (cd "$W/dl" && sha256sum "Inkwell-$1.zip" > SHA256SUMS); }
# The release list: name|tag|draft|prerelease|has SHA256SUMS. Each zip asset
# points at dl/Inkwell-<version>.zip, with that file's size.
cat > "$W/releases.py" <<'EOF'
import json, os, sys
w = sys.argv[1]
rows = [l.split("|") for l in sys.stdin.read().strip().splitlines()]
out = []
for name, tag, draft, pre, has_sums in rows:
    v = tag[1:]
    z = f"{w}/dl/Inkwell-{v}.zip"
    assets = [{"name": f"Inkwell-{v}.zip", "size": os.path.getsize(z) if os.path.exists(z) else 1,
               "browser_download_url": f"file://{z}"}]
    if has_sums == "1":
        assets.append({"name": "SHA256SUMS", "size": 84, "browser_download_url": f"file://{w}/dl/SHA256SUMS"})
    out.append({"name": name, "tag_name": tag, "draft": draft == "1", "prerelease": pre == "1", "assets": assets})
print(json.dumps(out))
EOF
releases() { python3 "$W/releases.py" "$W" > "$W/releases.json"; }
fail() { echo "update: $1" >&2; exit 1; }
as() { # version (or "unknown"), edition
    rm -f "$W/etc/version" "$W/etc/pw4-release"
    [ "$1" = unknown ] || echo "$1" > "$W/etc/version"
    [ "$2" = pw4 ] && touch "$W/etc/pw4-release"
    return 0
}
expect_check() {
    got=$(sh "$W/inkwell-update" check)
    [ "$got" = "$1" ] || fail "check as $2: got '$got', expected '$1'"
}
staged() { [ -f "$U/UPDATE_READY" ] || [ -f "$U/alpine.img.new" ] || [ -f "$U/boot.sh.new" ]; }

BOOT='roll_back() {'
make_zip 1.10.0 "$BOOT"
sums 1.10.0
size=$(wc -c < "$W/dl/Inkwell-1.10.0.zip" | tr -d ' ')
releases <<'EOF'
Inkwell 2.0.0 — Paperwhite 4|v2.0.0|0|0|0
Inkwell 1.13.0 — Paperwhite 4|v1.13.0|1|0|1
Inkwell 1.12.0 — Paperwhite 4|v1.12.0|0|1|1
Inkwell 1.11.0 — Common (PW3/PW4)|v1.11.0|0|0|1
Inkwell 1.10.0 — Paperwhite 4|v1.10.0|0|0|1
Inkwell 1.9.2 — Paperwhite 4|v1.9.2|0|0|1
Inkwell 1.3.0|v1.3.0|0|0|1
EOF

# Versions compare as numbers, prereleases come before their release, and
# drafts, prereleases, releases without checksums and the other edition are
# never offered.
as 1.9.10 pw4; expect_check "available 1.10.0 $size" "1.9.10 pw4"
as 1.9.2 pw4; expect_check "available 1.10.0 $size" "1.9.2 pw4"
as 1.10.0-rc.1 pw4; expect_check "available 1.10.0 $size" "1.10.0-rc.1 pw4"
as 1.10.0 pw4; expect_check "current 1.10.0" "1.10.0 pw4"
as 1.10.1 pw4; expect_check "current 1.10.1" "1.10.1 pw4"
as unknown pw4; expect_check "available 1.10.0 $size" "unknown pw4"
as 9b50a5e pw4; expect_check "available 1.10.0 $size" "a commit build"
as 1.4.0 common; expect_check "available 1.11.0 1" "1.4.0 common"
as 1.11.0 common; expect_check "current 1.11.0" "1.11.0 common"

# A good download is staged beside the running image, which stays as it was.
echo running > "$U/alpine.img"
as 1.9.2 pw4
sh "$W/inkwell-update" download > "$W/out" 2>&1 || fail "download: $(cat "$W/out")"
[ "$(cat "$U/UPDATE_READY")" = 1.10.0 ] || fail "UPDATE_READY does not name 1.10.0"
[ "$(cat "$U/alpine.img.new")" = "image 1.10.0" ] || fail "alpine.img.new is not the release's image"
[ "$(cat "$U/boot.sh.new")" = "$BOOT" ] || fail "boot.sh.new is not the release's boot.sh"
[ -f "$W/us/documents/Inkwell - roll back.sh" ] || fail "the library scripts were not copied"
[ "$(cat "$U/alpine.img")" = running ] || fail "the running image changed"
[ ! -e "$U/update" ] || fail "the download was left behind"

# Downloads that do not match SHA256SUMS are removed and nothing is staged,
# not even the update staged before: a changed zip, a sum for another file,
# and a sum that is not a whole hash.
refused() { # why
    if sh "$W/inkwell-update" download > "$W/out" 2>&1; then fail "$1: staged"; fi
    staged && fail "$1: left an update staged"
    [ ! -e "$W/us/linux/update/Inkwell-1.10.0.zip.part" ] || fail "$1: kept the bad download"
    [ "$(cat "$U/alpine.img")" = running ] || fail "$1: the running image changed"
}
mv "$W/dl/SHA256SUMS" "$W/sums.good"
cp "$W/dl/Inkwell-1.10.0.zip" "$W/good.zip"
make_zip 1.10.0 "$BOOT # changed"
cp "$W/sums.good" "$W/dl/SHA256SUMS"
refused "changed zip"
cp "$W/good.zip" "$W/dl/Inkwell-1.10.0.zip"
sed 's/Inkwell-1.10.0.zip/Inkwell-1.9.2.zip/' "$W/sums.good" > "$W/dl/SHA256SUMS"
refused "sum for another file"
sed 's/^\(.\{40\}\).* /\1 /' "$W/sums.good" > "$W/dl/SHA256SUMS"
refused "truncated sum"
grep -q checksum "$W/out" || fail "the checksum refusal does not say why"

# A release whose boot.sh cannot roll back is refused, even with a good sum.
make_zip 1.10.0 'echo old boot.sh'
sums 1.10.0
refused "boot.sh without roll_back"
grep -q USB "$W/out" || fail "the old boot.sh refusal does not point to USB"

# Not enough room for the download and the image: refused before downloading.
cp "$W/good.zip" "$W/dl/Inkwell-1.10.0.zip"
cp "$W/sums.good" "$W/dl/SHA256SUMS"
export FREE_KB=1000
refused "no space"
unset FREE_KB
grep -q "MB free" "$W/out" || fail "the space refusal does not say how much"

# Cancel removes a staged update.
sh "$W/inkwell-update" download > /dev/null 2>&1
staged || fail "the good release no longer stages"
sh "$W/inkwell-update" cancel > /dev/null
staged && fail "cancel left the update staged"

# Rolling back needs an earlier image; it only asks the next boot for it.
if sh "$W/inkwell-update" rollback > /dev/null; then fail "rollback without alpine.img.old"; fi
[ ! -e "$U/ROLLBACK" ] || fail "rollback without alpine.img.old was requested"
echo older > "$U/alpine.img.old"
sh "$W/inkwell-update" rollback > /dev/null
[ -f "$U/ROLLBACK" ] || fail "rollback was not requested"
[ "$(cat "$U/alpine.img")" = running ] || fail "rollback changed the running image"

echo "update: ok"
