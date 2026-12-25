#!/bin/sh
# fxprobe for armhf, static, in a container; OUT in .local/probe. The other trees: WAVEOD_DIR and GP150_DIR.
set -e
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../.." && pwd)
WAVEOD_DIR=$(cd "${WAVEOD_DIR:-$repo/../waveod}" && pwd)
GP150_DIR=$(cd "${GP150_DIR:-$repo/../waveod-gp150}" && pwd)
docker build -q -t waveod-armhf "$here"
mkdir -p "$repo/.local/probe"
docker run --rm -u "$(id -u):$(id -g)" -v "$repo:/w" -v "$WAVEOD_DIR:/waveod:ro" -v "$GP150_DIR:/waveod-gp150:ro" -w /w waveod-armhf sh -ec '
    for f in src/blocks/gp150/*.c; do
        arm-linux-gnueabihf-gcc -std=gnu11 -O3 -ffp-contract=off -fno-math-errno -march=armv8-a -mtune=cortex-a35 \
            -mfpu=neon-fp-armv8 -mfloat-abi=hard -mthumb -Isrc -I/waveod-gp150/src -I/waveod/src -Wno-unknown-pragmas -c $f \
            -o .local/probe/gp150_$(basename $f .c).o
    done'
docker run --rm -u "$(id -u):$(id -g)" -v "$repo:/w" -v "$WAVEOD_DIR:/waveod:ro" -v "$GP150_DIR:/waveod-gp150:ro" -w /w waveod-armhf arm-linux-gnueabihf-gcc -std=gnu11 -O2 \
    -march=armv8-a -mfpu=neon-fp-armv8 -mfloat-abi=hard -mthumb -static -Wl,-Ttext-segment=0x50000000 \
    -DWAVEOD_LINUX -Isrc -I/waveod-gp150/src -I/waveod/src -I/waveod-gp150/config/gp150 -Wall -Wno-unused-function -o .local/probe/fxprobe tools/wavebox/fxprobe/fxprobe.c \
    .local/probe/gp150_*.o \
    /waveod-gp150/src/engine/gp150/reloc.c /waveod-gp150/src/engine/gp150/vfx.c /waveod/src/engine/chain_prog.c /waveod/src/model/route.c /waveod/src/model/route_prog.c /waveod/src/fw/preset_format.c /waveod/src/fw/preset_default.c /waveod/src/fw/preset_controls.c /waveod/src/ui/i18n.c /waveod/src/ui/i18n_msgs.c /waveod/src/fw/crc32.c -lm
