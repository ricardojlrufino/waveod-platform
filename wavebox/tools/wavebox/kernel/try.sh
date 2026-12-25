#!/bin/sh
# Reboots the box. Usage: try.sh root@IP probe|compat
#   probe   same kernel; afterwards says whether U-Boot can write to the boot partition. Run it first.
#   compat  the test kernel for one boot (only after probe said yes)
set -e
box=${1:?usage: try.sh root@IP probe|compat}
what=${2:?usage: try.sh root@IP probe|compat}
wait_box() {
    sleep 20
    for i in $(seq 60); do ssh -o ConnectTimeout=3 "$box" true 2>/dev/null && return 0; sleep 3; done
    echo "the box did not come back: cycle its power" >&2; return 1
}
case $what in
probe)
    ssh "$box" 'rm -f /boot/uboot-wrote && cp /boot/boot.config.fatprobe /boot/boot.config && sync && (sleep 1; reboot) >/dev/null 2>&1 &'
    wait_box
    ssh "$box" 'cp /boot/boot.config.mainline /boot/boot.config; sync; test -f /boot/uboot-wrote && echo "U-Boot can write: yes" || { echo "U-Boot cannot write: no"; exit 1; }' ;;
compat)
    ssh "$box" 'test -f /boot/uboot-wrote && cp /boot/boot.config.compat /boot/boot.config && sync && (sleep 1; reboot) >/dev/null 2>&1 &'
    wait_box
    ssh "$box" 'uname -r; ls /dev/kvm /dev/ttyUSB0; grep GP150 /proc/asound/cards; ip -br link; grep ^release= /boot/boot.config' ;;
*)
    echo "probe or compat" >&2; exit 2 ;;
esac
