#!/bin/sh
# fxprobe for armhf, static, in a container; OUT in .local/probe
set -e
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../.." && pwd)
docker build -q -t waveod-armhf "$here"
mkdir -p "$repo/.local/probe"
docker run --rm -u "$(id -u):$(id -g)" -v "$repo:/w" -w /w waveod-armhf sh -ec '
    for f in src/blocks/gp150/*.c; do
        arm-linux-gnueabihf-gcc -std=gnu11 -O3 -ffp-contract=off -fno-math-errno -march=armv8-a -mtune=cortex-a35 \
            -mfpu=neon-fp-armv8 -mfloat-abi=hard -mthumb -Isrc -Wno-unknown-pragmas -c $f \
            -o .local/probe/gp150_$(basename $f .c).o
    done'
docker run --rm -u "$(id -u):$(id -g)" -v "$repo:/w" -w /w waveod-armhf arm-linux-gnueabihf-gcc -std=gnu11 -O2 \
    -march=armv8-a -mfpu=neon-fp-armv8 -mfloat-abi=hard -mthumb -static -Wl,-Ttext-segment=0x50000000 \
    -DWAVEOD_LINUX -Isrc -Iconfig/gp150 -Wall -Wno-unused-function -o .local/probe/fxprobe tools/wavebox/fxprobe/fxprobe.c \
    .local/probe/gp150_*.o \
    src/engine/gp150/reloc.c src/engine/gp150/vfx.c src/engine/chain_prog.c src/model/route.c src/model/route_prog.c src/fw/preset_format.c src/fw/preset_default.c src/fw/preset_controls.c src/ui/i18n.c src/ui/i18n_msgs.c src/fw/crc32.c -lm
