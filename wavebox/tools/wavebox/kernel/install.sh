#!/bin/sh
# Copies the test kernel to the box. What boots does not change (try.sh does that). Usage: install.sh root@IP
set -e
box=${1:?usage: install.sh root@IP}
K=$(cd "$(dirname "$0")/../../../.local/kernel" && pwd)
rel=$(cat "$K/out/release")
tar -C "$K/out" -czf "$K/test-kernel.tar.gz" Image "lib/modules/$rel" extra
scp "$K/test-kernel.tar.gz" "$box:/root/"
ssh "$box" sh -s "$rel" <<'BOX'
set -e
rel=$1; old=6.18.55-meson64
d=$(mktemp -d /root/test-kernel.XXXXXX)
tar -C "$d" -xzf /root/test-kernel.tar.gz --no-same-owner
rm -rf "/lib/modules/$rel/kernel"
mkdir -p "/lib/modules/$rel/extra"
cp -a "$d/lib/modules/$rel/." "/lib/modules/$rel/"
rm -f "/lib/modules/$rel/build"
cp "$d/extra/"*.ko "/lib/modules/$rel/extra/"
depmod "$rel"
cp "$d/Image" "/boot/vmlinuz-$rel"
[ -d "/boot/dtb-$rel" ] || cp -r "/boot/dtb-$old" "/boot/dtb-$rel"
rm -rf "$d"
m=/boot/boot.config.mainline
# one boot only: U-Boot puts the mainline config back before it starts the kernel, so a power cycle goes back
restore='cmd_restore=if ${cmd_read} ${loadaddr} boot.config.mainline; then fatwrite ${devtype} ${devnum}:${distro_bootpart} ${loadaddr} boot.config ${filesize}; fi'
{ sed "s/^release=.*/release=$rel/" $m; printf '%s\ncmd_pre_boot=run cmd_restore\n' "$restore"; } > /boot/boot.config.compat
# proves that this U-Boot can write the file: the running kernel, and a mark if it could
mark='cmd_mark=fatwrite ${devtype} ${devnum}:${distro_bootpart} ${loadaddr} uboot-wrote 4'
{ cat $m; printf '%s\ncmd_pre_boot=run cmd_mark\n' "$mark"; } > /boot/boot.config.fatprobe
sync
BOX
