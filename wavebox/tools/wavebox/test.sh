#!/bin/sh
# wavebox (the box's engine, vfx-arm64) under qemu, no sound card, driven by the panel's own code: panel/src/pedal_box.c speaks
# waveOD's group 0xF over a pty, as the panel does over the cable. tools/wavebox/test.sh [script]
# Needs .local/arm64/wavebox (arm64/build-box.sh), qemu-aarch64-static, gcc; models in .local/nam/*.nam. WAVEOD_VFX_DIR: the folder
# of *.va64 (default: UnpackedEffects/CONVERTE_VFX beside the repo's firmware tree). The other trees: WAVEOD_DIR, else ../waveod.
set -e
repo=$(cd "$(dirname "$0")/../.." && pwd)
WAVEOD_DIR=$(cd "${WAVEOD_DIR:-$repo/../waveod}" && pwd)
script=${1:-$repo/tools/wavebox/box-0xf.test}
rm -rf "$repo/.local/test" && mkdir -p "$repo/.local/test/nam"
cp "$repo"/.local/nam/*.nam "$repo/.local/test/nam/"
export WAVEOD_VFX_DIR=${WAVEOD_VFX_DIR:-$(cd "$repo/../../.." && pwd)/UnpackedEffects/CONVERTE_VFX}
cd "$repo"
gcc -std=gnu11 -O2 -Wall -DPEDAL_UART -Ipanel/src -Ipanel/include -Isrc -I"$WAVEOD_DIR/src" tools/wavebox/panelcli.c panel/src/pedal_box.c \
    panel/src/catalog.c "$WAVEOD_DIR/src/editor/lzo.c" -lm -o .local/test/panelcli
timeout 600 .local/test/panelcli - -- qemu-aarch64-static .local/arm64/wavebox --store .local/test/store.bin \
    --nam .local/test/nam --ir .local/irs --card none < "$script"
