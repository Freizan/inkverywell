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
sed -e "s|/mnt/us|$W/us|g" -e "/^current()/s|/etc/own|$W/etc|" -e "/^edition()/s|/etc/own|$W/etc|" \
    -e "s|^RELEASES=.*|RELEASES=file://$W/releases.json|" \
    -e "s|^OLD=.*|OLD=$W/old|" -e "s|^NEW=.*|NEW=$W/new|" \
    "$ROOT/src/rootfs/usr/local/bin/inkwell-update" > "$W/inkwell-update"
printf '#!/bin/sh\necho "Filesystem 1024-blocks Used Available Capacity Mounted"\necho "/dev/x 9 9 ${FREE_KB:-9999999} 1%% /"\n' > "$W/bin/df"
# The Kindle's mount: $W/new already holds the opened update.
printf '#!/bin/sh\n[ -z "${MOUNT_FAILS:-}" ]\n' > "$W/bin/kindle"
chmod +x "$W/bin/df" "$W/bin/kindle"

# This system, as its owner left it, with Doom removed: an app list in their order with Verso
# and a program of their own added, an entry that runs a release program, a release that shipped Minecraft, an
# extra path to keep, and a path that must never be copied.
mkdir -p "$W/old/etc/own" "$W/old/etc/dropbear" "$W/old/root" "$W/old/usr/local/bin" "$W/old/opt/mine"
cat > "$W/old/etc/own/apps" <<'EOF'
# Label|icon|command
Notes|page|/usr/local/bin/notes
Verso|book|sh /mnt/us/verso/verso.sh inkwell
Minecraft|cube|/usr/local/games/rd-kindle
Books|book|/usr/local/bin/books
Big Books|book|/usr/local/bin/books --big
Mine|gear|/usr/local/bin/mine --big
EOF
cat > "$W/old/etc/own/apps.release" <<'EOF'
# Label|icon|command
Doom|skull|/usr/local/bin/doom
Books|book|/usr/local/bin/books
Minecraft|cube|/usr/local/games/rd-kindle
Notes|page|/usr/local/bin/notes
EOF
{ cat "$ROOT/src/rootfs/etc/own/keep"; printf '/opt/mine\n/\n'; } > "$W/old/etc/own/keep"
echo "Dung's Kindle" > "$W/old/etc/own/name"
echo hostkey > "$W/old/etc/dropbear/dropbear_ed25519_host_key"
echo "my notes" > "$W/old/root/notes.txt"
echo "my program" > "$W/old/usr/local/bin/mine"
echo "old books" > "$W/old/usr/local/bin/books"
echo data > "$W/old/opt/mine/data"
# The next version as released: Books is now Library, Minecraft is gone,
# Maps is new, and Doom, which the owner removed, is still there.
new_image() {
    rm -rf "$W/new" && mkdir -p "$W/new/etc/own" "$W/new/etc/dropbear" "$W/new/root" "$W/new/usr/local/bin"
    printf '# Label|icon|command, as released\nLibrary|book|/usr/local/bin/books\nNotes|page|/usr/local/bin/notes\nDoom|skull|/usr/local/bin/doom\nMaps|globe|/usr/local/bin/maps\n' > "$W/new/etc/own/apps"
    cp "$W/new/etc/own/apps" "$W/new/etc/own/apps.release"
    cp "$ROOT/src/rootfs/etc/own/keep" "$W/new/etc/own/keep"
    echo "My Kindle" > "$W/new/etc/own/name"
    echo "new books" > "$W/new/usr/local/bin/books"
    echo "release file" > "$W/new/root/.profile"
}
new_image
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

# The owner's settings and apps went with it, and the release's own files
# and apps are the new version's.
carried() { # when, name
    printf '# Label|icon|command, as released\nNotes|page|/usr/local/bin/notes\nVerso|book|sh /mnt/us/verso/verso.sh inkwell\nLibrary|book|/usr/local/bin/books\nBig Books|book|/usr/local/bin/books --big\nMine|gear|/usr/local/bin/mine --big\nMaps|globe|/usr/local/bin/maps\n' > "$W/apps.want"
    cmp -s "$W/new/etc/own/apps" "$W/apps.want" || fail "$1: the apps are $(cat "$W/new/etc/own/apps")"
    [ "$(cat "$W/new/etc/own/name")" = "$2" ] || fail "$1: the name was not kept"
    [ "$(cat "$W/new/etc/dropbear/dropbear_ed25519_host_key")" = hostkey ] || fail "$1: the SSH host key was not kept"
    [ "$(cat "$W/new/root/notes.txt")" = "my notes" ] || fail "$1: /root was not kept"
    [ "$(cat "$W/new/usr/local/bin/mine")" = "my program" ] || fail "$1: the owner's app was not kept"
    [ "$(cat "$W/new/opt/mine/data")" = data ] || fail "$1: the owner's keep path was not kept"
    [ "$(cat "$W/new/usr/local/bin/books")" = "new books" ] || fail "$1: a release program was replaced"
    [ "$(grep -c '^/opt/mine$' "$W/new/etc/own/keep")" = 1 ] || fail "$1: the owner's keep path is not on the new list once"
}
carried "download" "Dung's Kindle"

# At shutdown the update takes the owner's latest settings, once over.
echo "Dung's PW4" > "$W/old/etc/own/name"
sh "$W/inkwell-update" carry > "$W/out" 2>&1 || fail "carry: $(cat "$W/out")"
carried "carry again" "Dung's PW4"
[ "$(cat "$U/UPDATE_READY")" = 1.10.0 ] || fail "carry again: the update is no longer ready"
# If it cannot copy them, the update is removed rather than installed without them.
if MOUNT_FAILS=1 sh "$W/inkwell-update" carry > "$W/out" 2>&1; then fail "carry with no mount succeeded"; fi
staged && fail "carry with no mount left the update staged"
new_image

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
