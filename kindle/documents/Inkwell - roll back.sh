#!/bin/sh
# Name: Inkwell: roll back
# Author: Pragyaan Gaur
# DontUseFBInk
# Goes back to the Inkwell that was installed before the last update, and
# reboots into it. boot.sh swaps the images before it mounts one.
D=/mnt/us/linux
say() {
    eips -c >/dev/null 2>&1
    eips 2 30 "$1" >/dev/null 2>&1
    eips 2 32 "$2" >/dev/null 2>&1
}
if [ ! -f "$D/alpine.img.old" ]; then
    say "Inkwell: no earlier version is kept." "Install one from its zip over USB."
    exit 1
fi
say "Going back to the earlier Inkwell..." "The Kindle reboots in a moment."
touch "$D/ROLLBACK" "$D/BOOT_OWN"
sync
sleep 2
reboot
