#!/bin/sh
# Runs wlan with its device paths moved into a scratch directory and stub
# commands, and checks the PW4 unloads bcmdhd only after wpa_supplicant has
# gone, loads it again on the way up, and the PW3 never touches its driver.
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
W=$(mktemp -d)
cleanup() {
    for f in "$W"/run/*.pid; do [ -f "$f" ] && kill "$(cat "$f")" 2>/dev/null || :; done
    rm -rf "$W"
}
trap cleanup EXIT HUP INT TERM
mkdir -p "$W/bin" "$W/run" "$W/us" "$W/net" "$W/proc"
sed -e "s|/proc/device-tree/compatible|$W/compatible|g" \
    -e "s|/proc/1/root/etc/sysconfig/platform_variables|$W/pv|" \
    -e "s|/proc/|$W/proc/|g" \
    -e "s|/var/log/own.log|$W/log|" -e "s|/run/|$W/run/|g" \
    -e "s|/mnt/us/linux|$W/us|" -e "s|/sys/class/net/wlan0|$W/net/wlan0|" \
    "$ROOT/src/rootfs/usr/local/bin/wlan" > "$W/wlan"
cat > "$W/pv" <<'EOF'
wifim_START_CMD_wifi="modprobe bcmdhd iface_name=wlan0 nvram_path=/x/nvram_wfo.txt"
wifim_STOP_CMD="modprobe -r bcmdhd"
EOF
printf 'ctrl_interface=/run/wpa_supplicant\nupdate_config=1\n' > "$W/us/wifi.conf"
# A daemon stub: stays alive with its pid in the -P or -p file, as the real ones do.
cat > "$W/bin/daemon" <<EOF
#!/bin/sh
while [ \$# -gt 0 ]; do case \$1 in -P | -p) pf=\$2 ;; esac; shift; done
sleep 30 & p=\$!
echo "\$p" > "\$pf"
mkdir -p "$W/proc/\$p"
basename "\$0" > "$W/proc/\$p/comm"
EOF
cat > "$W/bin/kindle" <<EOF
#!/bin/sh
echo "kindle \$*" >> "$W/calls"
if [ "\$2" = -r ]; then
    [ -f "$W/run/wpa_supplicant.pid" ] && echo "kindle: wpa_supplicant still running" >> "$W/calls"
    rm -rf "$W/net/wlan0" "$W/modules"
else
    mkdir "$W/net/wlan0" && echo "bcmdhd 1 0" > "$W/modules"
fi
EOF
printf '#!/bin/sh\ncat %s/modules 2>/dev/null\n' "$W" > "$W/bin/lsmod"
printf '#!/bin/sh\n[ -d %s/net/wlan0 ]\n' "$W" > "$W/bin/ifconfig"
printf '#!/bin/sh\necho "wpa_cli $*" >> %s/calls\n' "$W" > "$W/bin/wpa_cli"
cp "$W/bin/daemon" "$W/bin/wpa_supplicant"
cp "$W/bin/daemon" "$W/bin/udhcpc"
chmod +x "$W"/bin/* "$W/wlan"
PATH="$W/bin:$PATH"; export PATH

fail() { echo "wlan: $1" >&2; cat "$W/calls" "$W/log" >&2 2>/dev/null; exit 1; }
up() {
    sh "$W/wlan" up
    for _ in 1 2 3 4 5 6 7 8 9 10; do grep -q 'wlan up$' "$W/log" 2>/dev/null && break; sleep 0.5; done
    grep -q 'wlan up$' "$W/log" || fail "up never finished"
    rm -f "$W/log"
}

# PW4, at boot: boot.sh has loaded the driver, so up only starts the daemons.
printf 'fsl,imx6sll\0' > "$W/compatible"
mkdir "$W/net/wlan0"; echo "bcmdhd 1 0" > "$W/modules"
up
[ ! -f "$W/calls" ] || fail "boot loaded the driver again"
[ -f "$W/run/wpa_supplicant.pid" ] && [ -f "$W/run/udhcpc.wlan0.pid" ] || fail "boot started no daemons"

# A repeated up must not start a second set of daemons.
wpa=$(cat "$W/run/wpa_supplicant.pid")
dhcp=$(cat "$W/run/udhcpc.wlan0.pid")
up
[ "$wpa" = "$(cat "$W/run/wpa_supplicant.pid")" ] && [ "$dhcp" = "$(cat "$W/run/udhcpc.wlan0.pid")" ] || fail "duplicate startup"

# PW4, a suspend: down stops both daemons before the driver goes, up brings it back.
sh "$W/wlan" down
[ "$(cat "$W/calls")" = "kindle modprobe -r bcmdhd" ] || fail "down did not unload the idle driver"
[ ! -d "$W/net/wlan0" ] && [ ! -f "$W/run/udhcpc.wlan0.pid" ] || fail "down left Wi-Fi up"
rm "$W/calls"
touch "$W/us/wifi.off"
up
[ "$(cat "$W/calls")" = "kindle modprobe bcmdhd iface_name=wlan0 nvram_path=/x/nvram_wfo.txt
wpa_cli -p $W/run/wpa_supplicant -i wlan0 disconnect" ] || fail "up did not reload the driver and keep Wi-Fi off"
rm "$W/calls" "$W/us/wifi.off"

# PW3: the helper must leave the network alone, including the daemons.
wpa=$(cat "$W/run/wpa_supplicant.pid")
dhcp=$(cat "$W/run/udhcpc.wlan0.pid")
printf 'fsl,imx6sl\0' > "$W/compatible"
sh "$W/wlan" down
sh "$W/wlan" up
[ ! -f "$W/calls" ] || fail "the PW3's driver was touched"
[ "$wpa" = "$(cat "$W/run/wpa_supplicant.pid")" ] && [ "$dhcp" = "$(cat "$W/run/udhcpc.wlan0.pid")" ] || fail "the PW3's daemons were touched"
echo "wlan: ok"
