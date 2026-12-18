#!/bin/sh
# Boots boot.sh against a scratch userstore with stub mount, chroot and
# drivers, and checks how it installs a staged update, keeps it once its home
# screen comes up, and goes back to the previous image when it does not.
# An image file holds one word: old and new boot, crash makes the home screen
# keep crashing, hang never reaches it, and bad does not mount.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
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
# A power cut: with CUT set, the boot stops dead when it comes to move that file.
cat > "$W/bin/mv" <<'EOF2'
#!/bin/sh
for a; do
    [ "$a" = -f ] && continue
    case "$a" in */"${CUT:-none}") kill -9 $PPID; exit 1 ;; esac
    break
done
exec /bin/mv "$@"
EOF2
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
boot() {
    : > "$W/proc/mounts"; rm -f "$W/booted"
    if [ -f "$D/BOOT_OWN" ]; then sh "$D/boot.sh"; else echo stock > "$W/booted"; fi
}
expect() { # booted, alpine.img, boot.sh, alpine.img.old
    [ "$(tr '\n' ' ' < "$W/booted")" = "$1 " ] || fail "$2: booted $(tr '\n' ' ' < "$W/booted"), expected $1"
    [ "$(cat "$D/alpine.img")" = "$3" ] || fail "$2: alpine.img is $(cat "$D/alpine.img"), expected $3"
    [ "$(tail -n 1 "$D/boot.sh")" = "# build $4" ] || fail "$2: boot.sh is $(tail -n 1 "$D/boot.sh"), expected $4"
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

# A power cut part way through installing an update, after an earlier update
# left "older" as the fallback: Inkwell next starts the image it had.
install; echo older > "$D/alpine.img.old"; stage new
{ CUT=alpine.img sh "$D/boot.sh" || :; } 2>/dev/null
touch "$D/BOOT_OWN"; boot
expect "old" "power cut" old old none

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

echo "update-boot: ok"
