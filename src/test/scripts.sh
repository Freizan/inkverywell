#!/bin/sh
# Host tests with stubs for ssh-wifi, getmodel, own-init and boot.sh:
# password hashing state, resume/reject model downloads, crash guard and the
# 10/11/12/13 exit-code contract between own-init and boot.sh.
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
W=$(mktemp -d)
cleanup() {
    for pf in "$W/ssh-run/dropbear-wifi.pid"; do
        [ -f "$pf" ] && kill "$(cat "$pf")" 2>/dev/null || true
    done
    if [ -f "$W/sleep.pids" ]; then
        while read -r a b; do
            [ -n "${a:-}" ] && kill "$a" 2>/dev/null || true
            [ -n "${b:-}" ] && kill "$b" 2>/dev/null || true
        done < "$W/sleep.pids"
    fi
    rm -rf "$W"
}
trap cleanup EXIT HUP INT TERM
mkdir -p "$W/bin" "$W/run" "$W/us" "$W/etc" "$W/tmp" "$W/home"
export PATH="$W/bin:$PATH"

call() {
    echo "$(basename "$0") $*" >> "$W/calls"
}
fail() {
    echo "scripts: $1" >&2
    [ -f "$W/calls" ] && tail -40 "$W/calls" >&2 || true
    exit 1
}

# ---- ssh-wifi --------------------------------------------------------------
mkdir -p "$W/ssh-bin" "$W/ssh-us" "$W/ssh-run"
sed -e "s|^U=/mnt/us/linux|U=$W/ssh-us|" \
    -e "s|^PID=/run/dropbear-wifi.pid|PID=$W/ssh-run/dropbear-wifi.pid|" \
    "$ROOT/src/rootfs/usr/local/bin/ssh-wifi" > "$W/ssh-wifi"
cat > "$W/ssh-bin/dropbear" <<EOF
#!/bin/sh
echo "dropbear \$*" >> "$W/calls"
while [ \$# -gt 0 ]; do case \$1 in -P) pf=\$2 ;; esac; shift; done
/bin/sleep 30 &
echo \$! > "\$pf"
EOF
cat > "$W/ssh-bin/chpasswd" <<EOF
#!/bin/sh
cat >> "$W/chpasswd.out"
EOF
cat > "$W/ssh-bin/pkill" <<EOF
#!/bin/sh
echo "pkill \$*" >> "$W/calls"
EOF
chmod +x "$W/ssh-bin"/*
run_ssh() {
    PATH="$W/ssh-bin:$PATH" sh "$W/ssh-wifi" "$@"
}
printf 'not-a-hash\n' > "$W/ssh-us/ssh-password"
run_ssh password
grep -q '^root:\*$' "$W/chpasswd.out" || fail "invalid hash did not lock root"
printf '$6$salt$hash\r\n' > "$W/ssh-us/ssh-password"
run_ssh password
grep -q '^root:\$6\$salt\$hash$' "$W/chpasswd.out" || fail "valid hash not passed to chpasswd"
[ "$(run_ssh status)" = "off" ] || fail "status should be off"
run_ssh start
[ "$(run_ssh status)" = "on" ] || fail "start did not turn ssh-wifi on"
grep -q 'dropbear -R -p 2022' "$W/calls" || fail "start did not launch dropbear"
n1=$(grep -c 'dropbear -R -p 2022' "$W/calls")
run_ssh start
n2=$(grep -c 'dropbear -R -p 2022' "$W/calls")
[ "$n1" = "$n2" ] || fail "second start launched another dropbear"
run_ssh stop
[ ! -f "$W/ssh-run/dropbear-wifi.pid" ] || fail "stop left pid file"
grep -q 'pkill -f dropbear -R -p 2022' "$W/calls" || fail "stop did not pkill sessions"
rm -f "$W/calls" "$W/chpasswd.out"
run_ssh boot
[ "$(run_ssh status)" = "off" ] || fail "boot started without the flag"
touch "$W/ssh-us/ssh-wifi"
run_ssh boot
[ "$(run_ssh status)" = "on" ] || fail "boot did not start with the flag"
grep -q '^root:\$6\$salt\$hash$' "$W/chpasswd.out" || fail "boot did not apply password"
run_ssh stop
if run_ssh nope >/dev/null 2>&1; then fail "unknown ssh-wifi command accepted"; fi

# ---- getmodel --------------------------------------------------------------
mkdir -p "$W/gm-bin" "$W/gm-hf"
SUM=$(printf 'part1part2' | sha256sum | awk '{print $1}')
sed -e "s|^HF=https://huggingface.co/bartowski|HF=$W/gm-hf|" \
    -e "s|sum=[0-9a-f]*|sum=$SUM|g" \
    -e "s|sha256sum -c -s|sha256sum -c|" \
    "$ROOT/src/rootfs/usr/local/bin/getmodel" > "$W/getmodel"
cat > "$W/gm-bin/curl" <<EOF
#!/bin/sh
echo "curl \$*" >> "$W/calls"
out=""
while [ \$# -gt 0 ]; do
    case "\$1" in
        -o) out=\$2; shift 2 ;;
        *) shift ;;
    esac
done
mode=\$(cat "$W/gm.mode")
if [ "\$mode" = bad ]; then
    printf 'corrupt' > "\$out"
elif [ "\$mode" = resume ] && [ -s "\$out" ]; then
    printf 'part2' >> "\$out"
else
    printf 'part1part2' > "\$out"
fi
EOF
chmod +x "$W/gm-bin"/*
run_getmodel() {
    rm -f "$W/calls"
    PATH="$W/gm-bin:$PATH" GETMODEL_DIR="$W/gm-models" sh "$W/getmodel" "$@"
}
printf bad > "$W/gm.mode"
if run_getmodel smart >/dev/null 2>&1; then fail "bad model checksum accepted"; fi
[ ! -e "$W/gm-models/smollm2-360m-q4_0.gguf" ] || fail "bad model left final file"
[ ! -e "$W/gm-models/smollm2-360m-q4_0.gguf.part" ] || fail "bad model left part file"
printf ok > "$W/gm.mode"
run_getmodel smart >/dev/null || fail "good model download failed"
[ "$(cat "$W/gm-models/smollm2-360m-q4_0.gguf")" = "part1part2" ] || fail "model content"
run_getmodel smart >/dev/null || fail "already installed model failed"
[ "$(grep -c 'curl' "$W/calls" 2>/dev/null || echo 0)" = "0" ] || fail "installed model downloaded again"
rm -rf "$W/gm-models"
mkdir -p "$W/gm-models"
printf part1 > "$W/gm-models/smollm2-360m-q4_0.gguf.part"
printf resume > "$W/gm.mode"
run_getmodel smart >/dev/null || fail "resume download failed"
grep -q -- '-C -' "$W/calls" || fail "resume did not pass -C -"
[ "$(cat "$W/gm-models/smollm2-360m-q4_0.gguf")" = "part1part2" ] || fail "resume lost partial bytes"
[ ! -e "$W/gm-models/smollm2-360m-q4_0.gguf.part" ] || fail "resume left part file"
if run_getmodel nope >/dev/null 2>&1; then fail "unknown getmodel name accepted"; fi

# ---- own-init --------------------------------------------------------------
mkdir -p "$W/oi-bin" "$W/oi-us/linux" "$W/oi-run" "$W/oi-tmp" "$W/oi-etc" "$W/oi-sys/class/power_supply/bd71827_bat" "$W/oi-var/log"
printf '50\n' > "$W/oi-sys/class/power_supply/bd71827_bat/capacity"
mkdir -p "$W/oi-sys/class/backlight/bl"
sed -e "s|/tmp|$W/oi-tmp|g" \
    -e "s|export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin HOME=/root|export PATH=\"$W/oi-bin:\$PATH\" HOME=\"$W/oi-home\"|" \
    -e "s|^cd /$|cd \"$W\"|" \
    -e "s|/var/log|$W/oi-var/log|g" \
    -e "s|/run|$W/oi-run|g" \
    -e "s|/mnt/us/linux|$W/oi-us/linux|g" \
    -e "s|/etc/|$W/oi-etc/|g" \
    -e "s|/sys/class/|$W/oi-sys/class/|g" \
    -e "s|/proc/device-tree/compatible|$W/oi-compatible|g" \
    "$ROOT/src/rootfs/sbin/own-init" > "$W/oi-own-init"
for c in hostname apk ifconfig route timeout ntpd hwclock dashboard-fetch udhcpd wpa_supplicant wpa_cli udhcpc dropbear ssh-wifi wlan pidof killall fileserver mountpoint; do
    cat > "$W/oi-bin/$c" <<EOF
#!/bin/sh
echo "$c \$*" >> "$W/calls"
case "$c" in
    ifconfig) exit 0 ;;
    route) exit 1 ;;
    timeout|ntpd|hwclock|pidof) exit 1 ;;
esac
exit 0
EOF
done
cat > "$W/oi-bin/sleep" <<EOF
#!/bin/sh
case "\${1:-}" in
    1) exit 0 ;;
    20|120|600|900|21600)
        echo "\$\$ \$PPID" >> "$W/sleep.pids"
        exec /bin/sleep 300 ;;
    *) exec /bin/sleep "\${1:-1}" ;;
esac
EOF
cat > "$W/oi-bin/splash" <<EOF
#!/bin/sh
echo "splash \$*" >> "$W/calls"
EOF
cat > "$W/oi-bin/home" <<EOF
#!/bin/sh
f="$W/oi-home.codes"
code=\$(head -n 1 "\$f")
sed -i '1d' "\$f"
echo "home \$code" >> "$W/calls"
exit "\${code:-1}"
EOF
chmod +x "$W/oi-bin"/*

own_case() { # codes expected_rc expected_splash
    codes=$1
    want=$2
    splash_text=$3
    rm -f "$W/calls" "$W/oi-var/log/own.log" "$W/sleep.pids"
    rm -rf "$W/oi-run" "$W/oi-us/linux/battery.log"
    mkdir -p "$W/oi-run/own" "$W/oi-us/linux" "$W/oi-var/log"
    : > "$W/oi-var/log/own.log"
    printf '%s\n' $codes > "$W/oi-home.codes"
    set +e
    sh "$W/oi-own-init"
    rc=$?
    set -e
    [ "$rc" = "$want" ] || fail "own-init codes '$codes' exited $rc, wanted $want"
    grep -q "splash $splash_text" "$W/calls" || fail "own-init codes '$codes' splash '$splash_text' missing"
    if [ -f "$W/sleep.pids" ]; then
        while read -r a b; do
            [ -n "${a:-}" ] && kill "$a" 2>/dev/null || true
            [ -n "${b:-}" ] && kill "$b" 2>/dev/null || true
        done < "$W/sleep.pids"
        rm -f "$W/sleep.pids"
    fi
}
own_case "1 1 1 1 1" 13 "restarting"
grep -q 'home exited 1' "$W/oi-var/log/own.log" || fail "own-init did not log home exit"
grep -q 'home keeps crashing, handing back to the Kindle UI' "$W/oi-var/log/own.log" || fail "crash guard did not trigger"
[ "$(grep -c '^home ' "$W/calls")" -eq 5 ] || fail "crash guard did not stop after five crashes"
own_case "10" 10 "off to the Kindle UI"
grep -q 'fileserver stop' "$W/calls" || fail "own-init did not stop fileserver"
own_case "11" 11 "restarting"
own_case "12" 12 "powered off"

# ---- boot.sh exit-code contract -------------------------------------------
mkdir -p "$W/b-bin" "$W/b-us" "$W/b-own" "$W/b-tmp" "$W/b-proc/bus/input" "$W/b-etc" "$W/b-sys/block/loop0/loop"
printf 'g_file_storage 1 0\n' > "$W/b-lsmod"
printf '' > "$W/b-compatible"
printf 'B: ABS=1\n' > "$W/b-proc/bus/input/devices"
sed -e "s|/tmp/|$W/b-tmp/|g" \
    -e "s|/mnt/base-us/linux|$W/b-us|g" \
    -e "s|/mnt/own|$W/b-own|g" \
    -e "s|/proc/mounts|$W/b-mounts|g" \
    -e "s|/proc/\[0-9\]\*|$W/b-proc/[0-9]*|g" \
    -e "s|/proc/device-tree/compatible|$W/b-compatible|g" \
    -e "s|/proc/bus/input/devices|$W/b-proc/bus/input/devices|g" \
    -e "s|/sys/block/loop\*/loop/backing_file|$W/b-sys/block/loop*/loop/backing_file|g" \
    -e "s|/etc/sysconfig/platform_variables|$W/b-etc/platform_variables|g" \
    "$ROOT/src/linux/boot.sh" > "$W/b-tmp/boot.sh"
cat > "$W/b-bin/mount" <<EOF
#!/bin/sh
echo "mount \$*" >> "$W/calls"
src= dst= prev=0
for a in "\$@"; do
    if [ "\$prev" = 1 ]; then prev=0; continue; fi
    case "\$a" in -o|-t) prev=1 ;; *) if [ -z "\$src" ]; then src=\$a; else dst=\$a; fi ;; esac
done
echo "none \$dst ext3 rw 0 0" >> "$W/b-mounts"
EOF
cat > "$W/b-bin/umount" <<EOF
#!/bin/sh
echo "umount \$*" >> "$W/calls"
target=
for a in "\$@"; do case "\$a" in -*) ;; *) target=\$a ;; esac; done
awk -v t="\$target" '\$2 != t' "$W/b-mounts" > "$W/b-mounts.new"
mv "$W/b-mounts.new" "$W/b-mounts"
EOF
cat > "$W/b-bin/chroot" <<EOF
#!/bin/sh
echo "chroot \$*" >> "$W/calls"
case "\$*" in
    */usr/local/bin/splash*) exit "\$(cat "$W/b-splash.rc" 2>/dev/null || echo 0)" ;;
    */sbin/own-init*)
        rc=\$(cat "$W/b-own.rc" 2>/dev/null || echo 0)
        if [ "\$rc" = 13 ] && [ -f "$W/b-rearm" ]; then
            mv "$W/b-us/BOOT_OWN.trying" "$W/b-us/BOOT_OWN" 2>/dev/null || true
        fi
        exit "\$rc" ;;
    *) exit 0 ;;
esac
EOF
for c in reboot poweroff stop killall iptables rmmod modprobe e2fsck mntroot losetup; do
    cat > "$W/b-bin/$c" <<EOF
#!/bin/sh
echo "$c \$*" >> "$W/calls"
EOF
done
cat > "$W/b-bin/lsmod" <<EOF
#!/bin/sh
cat "$W/b-lsmod"
EOF
cat > "$W/b-bin/sleep" <<'EOF'
#!/bin/sh
exit 0
EOF
chmod +x "$W/b-bin"/*
export PATH="$W/b-bin:$PATH"

boot_case() { # own_rc splash_rc expect_reboot expect_poweroff rearm expected_flags
    own_rc=$1
    splash_rc=$2
    expect_reboot=$3
    expect_poweroff=$4
    rearm_flag=$5
    expected_flags=$6
    rm -f "$W/calls" "$W/b-mounts" "$W/b-us/boot.log" "$W/b-us/BOOT_OWN" "$W/b-us/BOOT_OWN.trying" "$W/b-us/STOCK_ONCE" "$W/b-rearm"
    rm -f "$W/b-tmp/ownlinux-boot.sh"
    : > "$W/b-mounts"
    : > "$W/b-us/boot.log"
    printf '%s\n' "$own_rc" > "$W/b-own.rc"
    printf '%s\n' "$splash_rc" > "$W/b-splash.rc"
    [ "$rearm_flag" = 1 ] && touch "$W/b-rearm"
    touch "$W/b-us/BOOT_OWN"
    set +e
    sh "$W/b-tmp/boot.sh"
    rc=$?
    set -e
    [ "$rc" = 0 ] || fail "boot.sh exited $rc for own-init $own_rc"
    grep -q "own-init exited $own_rc" "$W/b-us/boot.log" || fail "boot.sh did not run own-init for $own_rc"
    grep -q 'usr/local/bin/splash' "$W/calls" || fail "boot.sh did not show the splash for $own_rc"
    case "$expected_flags" in
        own)
            [ -f "$W/b-us/BOOT_OWN" ] && [ ! -f "$W/b-us/BOOT_OWN.trying" ] || fail "boot.sh did not rearm BOOT_OWN for $own_rc" ;;
        trying)
            [ -f "$W/b-us/BOOT_OWN.trying" ] && [ ! -f "$W/b-us/BOOT_OWN" ] || fail "boot.sh did not leave BOOT_OWN.trying for $own_rc" ;;
    esac
    if [ "$expect_reboot" = 1 ]; then
        grep -q '^reboot' "$W/calls" || fail "boot.sh did not reboot for $own_rc"
    else
        ! grep -q '^reboot' "$W/calls" || fail "boot.sh rebooted unexpectedly for $own_rc"
    fi
    if [ "$expect_poweroff" = 1 ]; then
        grep -q '^poweroff' "$W/calls" || fail "boot.sh did not power off for $own_rc"
    else
        ! grep -q '^poweroff' "$W/calls" || fail "boot.sh powered off unexpectedly for $own_rc"
    fi
    return 0
}
boot_case 10 0 1 0 0 own
[ -f "$W/b-us/STOCK_ONCE" ] || fail "boot.sh rc 10 did not request stock once"
boot_case 11 0 1 0 0 own
[ ! -f "$W/b-us/STOCK_ONCE" ] || fail "boot.sh rc 11 created STOCK_ONCE"
boot_case 12 0 0 1 0 own
boot_case 13 0 1 0 1 trying
boot_case 0 0 1 0 0 trying

# The one-shot stock request skips Inkwell entirely.
rm -f "$W/calls" "$W/b-mounts" "$W/b-us/BOOT_OWN" "$W/b-us/boot.log"
: > "$W/calls"
: > "$W/b-mounts"
: > "$W/b-us/boot.log"
touch "$W/b-us/STOCK_ONCE" "$W/b-us/BOOT_OWN"
sh "$W/b-tmp/boot.sh" || fail "stock-once boot failed"
[ ! -f "$W/b-us/STOCK_ONCE" ] || fail "stock-once flag not consumed"
grep -q 'stock boot requested' "$W/b-us/boot.log" || fail "stock-once boot did not log"
! grep -q '^chroot' "$W/calls" || fail "stock-once boot started Inkwell"

echo "scripts: ok"
