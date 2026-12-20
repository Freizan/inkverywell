#!/bin/sh
# Boots boot.sh against a scratch userstore with stub mount, chroot and
# drivers, and checks how it installs a staged update, keeps it once its home
# screen comes up, and goes back to the previous image when it does not.
# An image file holds one word: old and new boot, crash makes the home screen
# keep crashing, hang never reaches it, and bad does not mount.
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT HUP INT TERM
D=$W/base-us/linux
mkdir -p "$W/bin" "$W/tmp" "$W/own" "$W/proc/bus/input" "$W/sys" "$D"
echo "B: ABS=3" > "$W/proc/bus/input/devices"
sed -e "s|/tmp/|$W/tmp/|g" -e "s|/proc/|$W/proc/|g" -e "s|/sys/|$W/sys/|g" \
    -e "s|/mnt/base-us|$W/base-us|g" -e "s|/mnt/own|$W/own|g" \
    "$ROOT/src/linux/boot.sh" > "$W/boot.sh"

cat > "$W/bin/mount" <<EOF
#!/bin/sh
case "\$2" in
loop*) [ "\$(cat "\$5")" = bad ] && exit 1
    cat "\$5" > "$W/mounted"
    echo "/dev/loop0 \$6 ext3 rw 0 0" >> "$W/proc/mounts" ;;
*) echo "\$3 \$4 none rw 0 0" >> "$W/proc/mounts" ;;
esac
EOF
cat > "$W/bin/umount" <<EOF
#!/bin/sh
for a; do m=\$a; done
grep -vF " \$m " "$W/proc/mounts" > "$W/mounts.new" || :
mv "$W/mounts.new" "$W/proc/mounts"
EOF
# The splash returns at once; own-init boots whatever image is mounted.
cat > "$W/bin/chroot" <<EOF
#!/bin/sh
case "\$2" in */splash) exit 0 ;; esac
img=\$(cat "$W/mounted")
echo "\$img" >> "$W/booted"
case "\$img" in
crash) exit 13 ;;
hang) exit 137 ;;
*) [ -f "$D/BOOT_OWN.trying" ] && mv "$D/BOOT_OWN.trying" "$D/BOOT_OWN"; exit 11 ;;
esac
EOF
# mv, cp and rm go through a fault stub. FAIL_ON holds patterns, split by
# ";", for calls that fail as on a broken drive ("mv -f */boot.sh.new *").
# CUT_AT=n cuts the power just before the boot's nth call: the process in
# $W/victim dies on the spot.
cat > "$W/bin/fault" <<EOF
#!/bin/sh
name=\${0##*/}
if [ -n "\${CUT_AT:-}" ]; then
    n=\$((\$(cat "$W/count" 2>/dev/null || echo 0) + 1))
    echo "\$n" > "$W/count"
    [ "\$n" -eq "\$CUT_AT" ] && { kill -9 "\$(cat "$W/victim")"; exit 1; }
fi
call="\$name \$*"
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
for c in mv cp rm; do cp "$W/bin/fault" "$W/bin/$c"; done
REAL_PATH=$PATH; export REAL_PATH
for c in mntroot e2fsck losetup lsmod rmmod modprobe stop killall iptables reboot poweroff sleep; do
    printf '#!/bin/sh\n:\n' > "$W/bin/$c"
done
chmod +x "$W"/bin/*
PATH="$W/bin:$PATH"; export PATH

fail() { echo "update-boot: $1" >&2; cat "$D/boot.log" >&2; exit 1; }
# A fresh install of "old", armed as the default boot.
install() {
    rm -rf "$D" && mkdir -p "$D"
    echo old > "$D/alpine.img"
    { cat "$W/boot.sh"; echo "# build old"; } > "$D/boot.sh"
    : > "$D/boot.log"
    touch "$D/BOOT_OWN"
}
stage() {
    echo "$1" > "$D/alpine.img.new"
    { cat "$W/boot.sh"; echo "# build $1"; } > "$D/boot.sh.new"
    echo "2.0.0" > "$D/UPDATE_READY"
}
# What ownlinux.conf does at power on: boot.sh only while BOOT_OWN is there.
# A boot.sh that gives up leaves the stock UI too. The boot is the process
# in $W/victim, for CUT_AT.
boot() {
    : > "$W/proc/mounts"; rm -f "$W/booted" "$W/count" "$W/victim"
    if [ -f "$D/BOOT_OWN" ]; then
        FAIL_ON=${FAIL-} CUT_AT=${CUT-} sh -c 'echo $$ > "$1"; exec sh "$2"' _ "$W/victim" "$D/boot.sh" || :
    fi
    [ -s "$W/booted" ] || echo stock > "$W/booted"
}
# "Inkwell: start" from the stock UI, and the boot after it.
start() { touch "$D/BOOT_OWN"; boot; }
# A boot on a drive where calls matching $1 fail, and one cut at call $1.
failing() { FAIL=$1; boot; FAIL=; }
cut_at() { CUT=$1; boot; CUT=; }
image() { cat "$D/alpine.img" 2>/dev/null || echo none; }
build() { tail -n 1 "$D/boot.sh" 2>/dev/null | sed 's/^# build //' | grep . || echo none; }
expect() { # booted, why, alpine.img, boot.sh, alpine.img.old
    [ "$(tr '\n' ' ' < "$W/booted")" = "$1 " ] || fail "$2: booted $(tr '\n' ' ' < "$W/booted"), expected $1"
    [ "$(image)" = "$3" ] || fail "$2: alpine.img is $(image), expected $3"
    [ "$(build)" = "$4" ] || fail "$2: boot.sh is $(build), expected $4"
    [ "$(cat "$D/alpine.img.old" 2>/dev/null || echo none)" = "$5" ] || fail "$2: alpine.img.old is not $5"
}
gone() { for f; do [ ! -e "$D/$f" ] || fail "$f is still there"; done; }

# Nothing staged: an ordinary boot changes nothing.
install; boot
expect "old" "plain boot" old old none

# A staged update boots straight away, and the next boot keeps it.
install; stage new; boot
expect "new" "update" new new old
[ "$(cat "$D/UPDATE_TRYING")" = 2.0.0 ] || fail "the trial is not marked"
[ "$(tail -n 1 "$D/boot.sh.old")" = "# build old" ] || fail "boot.sh.old is not the old boot.sh"
gone UPDATE_READY alpine.img.new boot.sh.new
grep -q "boot switched" "$D/boot.log" || fail "the new boot.sh did not carry on the boot"
boot
expect "new" "confirm" new new old
gone UPDATE_TRYING

# The home screen keeps crashing: own-init hands over to the stock UI, and
# the next Inkwell boot ("Inkwell: start") brings back the old image.
install; stage crash; boot
expect "crash" "crash" crash crash old
boot
expect "stock" "after crash" crash crash old
touch "$D/BOOT_OWN"; boot
expect "old" "roll back after crash" old old none
gone UPDATE_TRYING boot.sh.old
boot
expect "old" "after roll back" old old none

# The new image hangs and the owner holds power: the same way back.
install; stage hang; boot
touch "$D/BOOT_OWN"; boot
expect "old" "roll back after hang" old old none

# An image that does not mount goes back within the same boot.
install; stage bad; boot
expect "old" "bad image" old old none
gone UPDATE_TRYING
[ -f "$D/BOOT_OWN" ] || fail "bad image: Inkwell is no longer the default boot"

# The owner asks for the previous version after a good update.
install; stage new; boot; boot
touch "$D/ROLLBACK"; boot
expect "old" "rollback request" old old none
gone ROLLBACK UPDATE_TRYING

# A rollback request with nothing to go back to only clears the request.
install; touch "$D/ROLLBACK"; boot
expect "old" "rollback without old" old old none
gone ROLLBACK

# Without a durable one-shot flag, the trial must not start.
install; stage new; failing "mv */BOOT_OWN */BOOT_OWN.trying"
expect "stock" "cannot disarm boot flag" old old none
[ -f "$D/UPDATE_READY" ] || fail "could not disarm: staged update was lost"
boot
expect "new" "disarm on retry" new new old

# Each step of the install fails, as on a drive that has turned bad. Before
# UPDATE_TRYING nothing has moved, so this version boots and the update waits;
# after it, the previous pair goes back in the same boot.
for f in "rm -f */alpine.img.old *" "mv -f */UPDATE_READY */UPDATE_TRYING"; do
    install; stage new; failing "$f"
    expect "old" "$f fails" old old none
    [ -f "$D/UPDATE_READY" ] || fail "$f fails: the update was dropped"
    boot
    expect "new" "$f, then the next boot" new new old
done
for f in "cp */boot.sh */boot.sh.old.part" "mv -f */boot.sh.old.part */boot.sh.old" \
    "mv -f */boot.sh.new */boot.sh" "mv -f */alpine.img */alpine.img.old" "mv -f */alpine.img.new */alpine.img"; do
    install; stage new; failing "$f"
    expect "old" "$f fails" old old none
    gone UPDATE_TRYING UPDATE_READY boot.sh.old alpine.img.new boot.sh.new
done

# Putting the previous pair back fails too: the stock UI comes up, nothing is
# booted from a mismatched pair, and the markers stay. Once the drive works,
# "Inkwell: start" finishes the roll back.
for f in "mv -f */alpine.img.old */alpine.img" "mv -f */boot.sh.old */boot.sh" "rm -f *UPDATE_TRYING*"; do
    install; stage new; failing "mv -f */alpine.img.new */alpine.img;$f"
    expect "stock" "install and $f fail" "$(image)" "$(build)" "$(cat "$D/alpine.img.old" 2>/dev/null || echo none)"
    [ -f "$D/UPDATE_TRYING" ] || fail "install and $f fail: UPDATE_TRYING went"
    boot; start
    expect "old" "after install and $f fail" old old none
    gone UPDATE_TRYING boot.sh.old
done
# The same for a roll back at the start of a boot, after a trial that crashed.
install; stage crash; boot; boot
touch "$D/BOOT_OWN"; failing "mv -f */alpine.img.old */alpine.img"
expect "stock" "crash, restore fails" crash crash old
[ -f "$D/UPDATE_TRYING" ] && [ -f "$D/BOOT_OWN.trying" ] || fail "crash, restore fails: a marker went"
start
expect "old" "crash, then Inkwell: start" old old none

# The same when a new image that does not mount cannot be undone.
install; stage bad; failing "mv -f */alpine.img.old */alpine.img"
expect "stock" "bad image, restore fails" bad bad old
[ -f "$D/UPDATE_TRYING" ] && [ -f "$D/BOOT_OWN.trying" ] || fail "bad image, restore fails: a marker went"
boot; start
expect "old" "bad image, then Inkwell: start" old old none

# A good update whose trial marker cannot be cleared is still kept.
install; stage new; boot
failing "rm -f */UPDATE_TRYING"
expect "new" "confirm cannot clear" new new old
boot
expect "new" "confirm" new new old
gone UPDATE_TRYING

# The power goes before each step of a boot that installs an update, after an
# earlier update left "older" as the fallback. However far it got, Inkwell
# then boots a matching image and boot.sh, old or new, with "old" as the
# fallback of "new", and the next boots settle with no markers left.
n=1
while :; do
    install; echo older > "$D/alpine.img.old"; stage new
    cut_at "$n" 2>/dev/null
    calls=$(cat "$W/count")
    [ -f "$D/BOOT_OWN" ] || start
    for _ in 1 2 3; do boot; done
    img=$(image)
    case "$img" in old | new) ;; *) fail "cut $n: alpine.img is $img" ;; esac
    expect "$img" "cut $n" "$img" "$img" "$([ "$img" = new ] && echo old || echo none)"
    gone UPDATE_TRYING UPDATE_READY ROLLBACK
    [ "$calls" -ge "$n" ] || break
    n=$((n + 1))
done
[ "$n" -gt 10 ] || fail "only $n steps were cut"

echo "update-boot: ok ($n power cuts)"
