#!/bin/sh
# The box's out-of-tree modules (Wi-Fi W1: aml_sdio, vlsicomm; Bluetooth: sdio_bt) against the kernel of build.sh.
# Sources in .local/kernel/w1, copied from the box's /root/build (CoreELEC/w1-aml and thanhnhu/aml_bt, patched there).
set -e
here=$(cd "$(dirname "$0")" && pwd)
K=$(cd "$here/../../../.local/kernel" && pwd)
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$K:/k" -w /k/w1 waveod-kbuild sh -ec '
A="ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- LOCALVERSION=-meson64-compat"
# the Wi-Fi Makefile takes every *.c there, the *.mod.c of a previous build among them: clean first
make -C /k/build M=/k/w1/w1-aml/project_w1/vmac $A clean
make -C /k/build M=/k/w1/aml_bt/aml_bt/sdio_driver_bt $A clean
make -C /k/build M=/k/w1/w1-aml/project_w1/vmac $A modules
make -C aml_bt/aml_bt/sdio_driver_bt KERNEL_SRC=/k/build $A KBUILD_MODPOST_WARN=1 EXTRA_SYMBOLS_PATH=/k/w1/w1-aml/project_w1/vmac/Module.symvers
mkdir -p /k/out/extra
find w1-aml aml_bt -name "*.ko" -exec cp {} /k/out/extra/ \;
'
