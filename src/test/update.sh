#!/bin/sh
# Runs inkwell-update against a fake GitHub release list with file:// assets,
# and checks which release it picks for each version and edition, that it
# stages only a download that matches SHA256SUMS, that it never touches
# the running alpine.img, and that no failed step or power cut leaves an
# update ready that is not whole, or removes or readies alpine.img.new while
# a loop device still holds it.
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT HUP INT TERM
U=$W/us/linux
mkdir -p "$W/bin" "$W/etc" "$W/dl" "$U"
sed -e "s|/mnt/us|$W/us|g" -e "/^current()/s|/etc/own|$W/etc|" -e "/^edition()/s|/etc/own|$W/etc|" \
    -e "s|^RELEASES=.*|RELEASES=file://$W/releases.json|" \
    -e "s|^OLD=.*|OLD=$W/old|" -e "s|^NEW=.*|NEW=$W/new|" -e "s|/sys/block|$W/sys/block|" \
    "$ROOT/src/rootfs/usr/local/bin/inkwell-update" > "$W/inkwell-update"
printf '#!/bin/sh\necho "Filesystem 1024-blocks Used Available Capacity Mounted"\necho "/dev/x 9 9 ${FREE_KB:-9999999} 1%% /"\n' > "$W/bin/df"
# The Kindle's mount and its one loop device: $W/new already holds the
# opened update. MOUNT_FAILS fails the mount, MOUNT_LEAKS fails it with the
# loop left attached, UMOUNT_FAILS fails the umount, and UMOUNT_LEAKS
# reports success with the loop still attached.
LOOP=$W/sys/block/loop0/loop
cat > "$W/bin/kindle" <<EOF
#!/bin/sh
case "\$1" in
mount) [ -z "\${MOUNT_FAILS:-}" ] || exit 1
    mkdir -p "$LOOP" && echo "\$6" > "$LOOP/backing_file"
    [ -z "\${MOUNT_LEAKS:-}" ] ;;
umount) [ -z "\${UMOUNT_FAILS:-}" ] || exit 1
    [ -n "\${UMOUNT_LEAKS:-}" ] || rm -rf "$W/sys/block/loop0" ;;
esac
EOF
# mv, cp, rm, unzip and mkdir go through a fault stub. FAIL_ON holds
# patterns, split by ";", for calls that fail ("mv -f */boot.sh *"). CUT_AT=n
# cuts the power just before the nth call: the process in $W/victim dies on
# the spot. Moving or removing alpine.img.new, or marking it ready, while the
# loop holds it is written to $W/violations.
cat > "$W/bin/fault" <<EOF
#!/bin/sh
name=\${0##*/}
call="\$name \$*"
if [ -n "\${CUT_AT:-}" ]; then
    n=\$((\$(cat "$W/count" 2>/dev/null || echo 0) + 1))
    echo "\$n" > "$W/count"
    [ "\$n" -eq "\$CUT_AT" ] && { kill -9 "\$(cat "$W/victim")"; exit 1; }
fi
if [ -f "$LOOP/backing_file" ]; then
    case "\$call" in
    rm*alpine.img.new | rm*alpine.img.new\ * | mv*alpine.img.new | mv*alpine.img.new\ * | mv*UPDATE_READY)
        echo "\$call" >> "$W/violations" ;;
    esac
fi
set -f
IFS=';'
for p in \${FAIL_ON:-}; do
    case "\$call" in \$p)
        # A cp that fails, as on a full drive, may leave part of its copy.
        if [ "\$name" = cp ]; then
            for a; do src=\${dst-}; dst=\$a; done
            [ -f "\$src" ] && head -c 10 "\$src" > "\$dst"
        fi
        exit 1 ;;
    esac
done
PATH=\$REAL_PATH exec "\$name" "\$@"
EOF
for c in mv cp rm unzip mkdir; do cp "$W/bin/fault" "$W/bin/$c"; done
chmod +x "$W/bin/df" "$W/bin/kindle" "$W"/bin/*
REAL_PATH=$PATH; export REAL_PATH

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
Clock|calendar|/usr/local/bin/clock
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
echo "my own program" > "$W/old/usr/local/bin/mine"
echo "my clock" > "$W/old/usr/local/bin/clock"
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
main_releases() { releases <<'EOF'
Inkwell 2.0.0 — Paperwhite 4|v2.0.0|0|0|0
Inkwell 1.13.0 — Paperwhite 4|v1.13.0|1|0|1
Inkwell 1.12.0 — Paperwhite 4|v1.12.0|0|1|1
Inkwell 1.11.0 — Common (PW3/PW4)|v1.11.0|0|0|1
Inkwell 1.10.0 — Paperwhite 4|v1.10.0|0|0|1
Inkwell 1.9.2 — Paperwhite 4|v1.9.2|0|0|1
Inkwell 1.3.0|v1.3.0|0|0|1
EOF
}
main_releases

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

# The beta channel, a file on the drive, also takes prereleases, ordered by
# their numbers, and still takes a newer stable release.
sh "$W/inkwell-update" channel beta
[ "$(sh "$W/inkwell-update" channel)" = beta ] && [ -f "$U/update-beta" ] || fail "the beta channel was not set"
as 1.10.0 pw4; expect_check "available 1.12.0 1" "beta 1.10.0 pw4"
releases <<'EOF'
Inkwell 1.7.0-beta.11 — Paperwhite 4|v1.7.0-beta.11|0|1|1
Inkwell 1.7.0-beta.10 — Common (PW3/PW4)|v1.7.0-beta.10|0|1|1
Inkwell 1.7.0-beta.9 — Common (PW3/PW4)|v1.7.0-beta.9|0|1|1
Inkwell 1.6.0 — Common (PW3/PW4)|v1.6.0|0|0|1
EOF
as 1.7.0-beta.9 common; expect_check "available 1.7.0-beta.10 1" "beta 1.7.0-beta.9"
as 1.7.0-beta.10 common; expect_check "current 1.7.0-beta.10" "beta 1.7.0-beta.10"
as 1.6.0 common; expect_check "available 1.7.0-beta.10 1" "beta 1.6.0"
sh "$W/inkwell-update" channel stable
[ "$(sh "$W/inkwell-update" channel)" = stable ] && [ ! -f "$U/update-beta" ] || fail "the stable channel was not set"
as 1.6.0 common; expect_check "current 1.6.0" "stable 1.6.0"
as 1.6.0-beta.3 common; expect_check "available 1.6.0 1" "stable 1.6.0-beta.3"
main_releases

# Releases come from the repository that built the image, or upstream.
repo_url() {
    sed "s|/etc/own/release-repo|$W/etc/release-repo|" "$ROOT/src/rootfs/usr/local/bin/inkwell-update" |
        grep -E '^(REPO|RELEASES)=' > "$W/repo.sh"
    (. "$W/repo.sh"; echo "$RELEASES")
}
[ "$(repo_url)" = https://api.github.com/repos/pragyaangaur/inkwell/releases ] || fail "the default repository is $(repo_url)"
echo jellydn/inkwell > "$W/etc/release-repo"
[ "$(repo_url)" = https://api.github.com/repos/jellydn/inkwell/releases ] || fail "the image's repository is not used"
rm "$W/etc/release-repo"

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
# A second helper cannot cancel a staged update while the first owns it.
mkdir "$W/new.lock"
if sh "$W/inkwell-update" cancel > "$W/out" 2>&1; then fail "concurrent cancel succeeded"; fi
[ -f "$U/UPDATE_READY" ] && [ -f "$U/alpine.img.new" ] || fail "concurrent cancel changed staged files"
rmdir "$W/new.lock"

# The owner's settings and apps went with it, and the release's own files
# and apps are the new version's.
carried() { # when, name
    printf '# Label|icon|command, as released\nNotes|page|/usr/local/bin/notes\nVerso|book|sh /mnt/us/verso/verso.sh inkwell\nLibrary|book|/usr/local/bin/books\nBig Books|book|/usr/local/bin/books --big\nMine|gear|/usr/local/bin/mine --big\nClock|calendar|/usr/local/bin/clock\nMaps|globe|/usr/local/bin/maps\n' > "$W/apps.want"
    cmp -s "$W/new/etc/own/apps" "$W/apps.want" || fail "$1: the apps are $(cat "$W/new/etc/own/apps")"
    [ "$(cat "$W/new/etc/own/name")" = "$2" ] || fail "$1: the name was not kept"
    [ "$(cat "$W/new/etc/dropbear/dropbear_ed25519_host_key")" = hostkey ] || fail "$1: the SSH host key was not kept"
    [ "$(cat "$W/new/root/notes.txt")" = "my notes" ] || fail "$1: /root was not kept"
    [ "$(cat "$W/new/usr/local/bin/mine")" = "my own program" ] || fail "$1: the owner's app was not kept"
    [ "$(cat "$W/new/usr/local/bin/clock")" = "my clock" ] || fail "$1: the owner's second app was not kept"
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

# ---- failures and power cuts ------------------------------------------------

# Runs inkwell-update as the process in $W/victim, with the faults in FAIL
# and CUT and the loop fault named in LEAK, such as UMOUNT_FAILS.
upd() {
    rm -f "$W/count" "$W/victim"
    env ${LEAK:+"$LEAK=1"} FAIL_ON="${FAIL-}" CUT_AT="${CUT-}" sh -c 'echo $$ > "$1"; shift; exec sh "$@"' _ "$W/victim" "$W/inkwell-update" "$@" > "$W/out" 2>&1
}
loop_open() { [ -f "$LOOP/backing_file" ]; }
reboot() { rm -rf "$W/sys/block" "$W/new.lock"; }
clean() { # why: nothing was done while the loop held the image
    [ ! -s "$W/violations" ] || fail "$1: $(cat "$W/violations")"
}
# A staged update must be whole: the release's image and boot.sh, carried.
whole() { # why
    [ "$(cat "$U/alpine.img.new")" = "image 1.10.0" ] || fail "$1: alpine.img.new is not whole"
    [ "$(cat "$U/boot.sh.new")" = "$BOOT" ] || fail "$1: boot.sh.new is not whole"
    carried "$1" "$(cat "$W/old/etc/own/name")"
}
reset() { reboot; rm -f "$W/violations"; sh "$W/inkwell-update" cancel > /dev/null; new_image; }
retry_ok() { # why: once the fault is gone, an update stages as normal
    reboot; new_image
    upd download || fail "$1, then again: $(cat "$W/out")"
    whole "$1, then again"
    clean "$1, then again"
}
make_zip 1.10.0 "$BOOT"; sums 1.10.0

# The image cannot be closed after the copy, or closes in name only: the
# update is not marked ready and its file stays, and nothing replaces or
# removes it until a restart has let go of the loop.
for leak in UMOUNT_FAILS UMOUNT_LEAKS MOUNT_LEAKS; do
    reset
    LEAK=$leak
    if upd download; then fail "$leak: download succeeded"; fi
    LEAK=
    loop_open || fail "$leak: the stub did not leave the loop open"
    [ ! -e "$U/UPDATE_READY" ] || fail "$leak: marked ready while open"
    [ -f "$U/alpine.img.new" ] || fail "$leak: removed while open"
    for cmd in download cancel; do
        echo 1.10.0 > "$U/UPDATE_READY"
        if upd "$cmd"; then fail "$leak: $cmd replaced or removed the open image"; fi
        [ ! -e "$U/UPDATE_READY" ] || fail "$leak: a refused $cmd left it ready"
    done
    echo 1.10.0 > "$U/UPDATE_READY"
    if upd carry; then fail "$leak: carry at shutdown used the open image"; fi
    [ ! -e "$U/UPDATE_READY" ] || fail "$leak: carry at shutdown left it ready"
    [ -f "$U/alpine.img.new" ] || fail "$leak: carry at shutdown removed it"
    clean "$leak"
    retry_ok "$leak"
done

# Each other step fails: nothing is marked ready, nothing stays open, and the
# running image is untouched.
for f in "rm -f */UPDATE_READY */alpine.img.new *" "unzip -p * linux/boot.sh" "unzip -p * linux/alpine.img" \
    "mv -f */alpine.img.new.part */alpine.img.new" "mkdir -p */new" "rm -rf */new/root" "mkdir -p */new/opt" \
    "cp -a */old/root */new/root" "mv -f */keep.new */keep" "cp -a */old/usr/local/bin/mine *" \
    "unzip -o -q *" "mv -f */update/boot.sh */boot.sh.new" "mv -f */UPDATE_READY.part */UPDATE_READY"; do
    reset
    FAIL=$f
    if upd download; then fail "$f fails: download succeeded"; fi
    FAIL=
    [ ! -e "$U/UPDATE_READY" ] || fail "$f fails: marked ready"
    loop_open && fail "$f fails: left the image open"
    [ "$(cat "$U/alpine.img")" = running ] || fail "$f fails: the running image changed"
    clean "$f fails"
    retry_ok "$f fails"
done

# The copy at shutdown fails: the update is dropped, never left ready.
for f in "mount" "cp -a */old/root */new/root" "mv -f */UPDATE_READY.part */UPDATE_READY"; do
    reset; upd download || fail "download: $(cat "$W/out")"
    if [ "$f" = mount ]; then LEAK=MOUNT_FAILS; else FAIL=$f; fi
    if upd carry; then fail "carry, $f fails: succeeded"; fi
    LEAK='' FAIL=''
    [ ! -e "$U/UPDATE_READY" ] || fail "carry, $f fails: left it ready"
    loop_open && fail "carry, $f fails: left the image open"
    clean "carry, $f fails"
done

# The power goes before each step of a download, then of the copy at
# shutdown. After the restart an update is either ready and whole or not
# ready, and a new download stages it.
for cmd in download carry; do
    n=1
    while :; do
        reset
        [ "$cmd" = download ] || upd download || fail "download: $(cat "$W/out")"
        CUT=$n
        { upd "$cmd" || :; } 2>/dev/null
        CUT=
        calls=$(cat "$W/count" 2>/dev/null || echo 0)
        reboot
        clean "$cmd cut at $n"
        [ ! -e "$U/UPDATE_READY" ] || whole "$cmd cut at $n"
        [ "$calls" -ge "$n" ] || break
        retry_ok "$cmd cut at $n"
        n=$((n + 1))
    done
    [ "$n" -gt 10 ] || fail "$cmd: only $n steps were cut"
    echo "update: $cmd survived $((n - 1)) power cuts"
done

echo "update: ok"
