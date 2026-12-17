#!/bin/sh
# Builds the 6.18.55 of the box with CONFIG_COMPAT, from ../box.config (the box's /boot/config-6.18.55-meson64).
# Run prepare.sh first. Output in .local/kernel/out: Image and lib/modules/<release>.
set -e
here=$(cd "$(dirname "$0")" && pwd)
K=$(cd "$here/../../../.local/kernel" && pwd)
docker build -q -t waveod-kbuild "$here"
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$K:/k" -w /k/linux-6.18.55 waveod-kbuild sh -ec '
M="make O=/k/build ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- CROSS_COMPILE_COMPAT=arm-linux-gnueabihf- LOCALVERSION=-meson64-compat"
mkdir -p /k/build /k/out
cp /k/box.config /k/build/.config
scripts/config --file /k/build/.config -e COMPAT
$M olddefconfig
grep -E "^CONFIG_(COMPAT|KVM|ARM64_4K_PAGES|RT_GROUP_SCHED|PREEMPT)=" /k/build/.config
$M -j"$(nproc)" Image modules
$M INSTALL_MOD_PATH=/k/out INSTALL_MOD_STRIP=1 modules_install
cp /k/build/arch/arm64/boot/Image /k/out/Image
$M -s kernelrelease > /k/out/release
'
