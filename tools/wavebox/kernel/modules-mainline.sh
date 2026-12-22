#!/bin/sh
# The box's Wi-Fi modules (W1: aml_sdio, vlsicomm) against the kernel it runs, 6.18.55-meson64: modules.sh makes them for
# the -compat test kernel. Builds only, nothing goes to the box. After prepare.sh and build.sh (the source and the
# waveod-kbuild image), with the box's config:
#   mkdir -p .local/kernel-mainline && scp root@IP:/boot/config-6.18.55-meson64 .local/kernel-mainline/
# Output: .local/kernel-mainline/out. That kernel has no MODVERSIONS: a module that loads may still disagree with it on a
# structure if its patches differ from ours, so the first load is a test (it can hang the box).
set -e
local=$(cd "$(dirname "$0")/../../../.local" && pwd)
K=$local/kernel N=$local/kernel-mainline rel=6.18.55-meson64
[ -f "$N/config-$rel" ] || { echo "no $N/config-$rel (see the top of this script)"; exit 1; }
[ -d "$N/w1" ] || cp -a "$K/w1" "$N/w1"         # a copy: the objects of the -compat build stay as they are
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$K:/k:ro" -v "$N:/n" waveod-kbuild sh -ec '
A="ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- LOCALVERSION=-meson64"
W=/n/w1/w1-aml/project_w1/vmac
mkdir -p /n/build /n/out
cp /n/config-6.18.55-meson64 /n/build/.config
make -s -C /k/linux-6.18.55 O=/n/build $A olddefconfig
make -s -C /k/linux-6.18.55 O=/n/build $A -j"$(nproc)" modules_prepare
touch /n/build/Module.symvers                    # no full build: the symbols are checked by hand against System.map
make -s -C /n/build M=$W $A clean
make -s -C /n/build M=$W $A -j"$(nproc)" KBUILD_MODPOST_WARN=1 modules
find /n/w1/w1-aml -name "*.ko" -exec cp {} /n/out/ \;
' > "$N/build.log" 2>&1 || { tail -20 "$N/build.log"; exit 1; }
ls -l "$N/out"
