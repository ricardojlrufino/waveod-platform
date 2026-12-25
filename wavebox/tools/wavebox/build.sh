#!/bin/sh
# wavebox-x32 for armhf and waveod-nam (NAM Full) for aarch64, static, in containers: .local/box/. After fxprobe/nambench.sh (NAM sources and
# objects in .local/nam). The other trees: WAVEOD_DIR and GP150_DIR, else ../waveod and ../waveod-gp150 beside wavebox/.
set -e
repo=$(cd "$(dirname "$0")/../.." && pwd)
WAVEOD_DIR=$(cd "${WAVEOD_DIR:-$repo/../waveod}" && pwd)
GP150_DIR=$(cd "${GP150_DIR:-$repo/../waveod-gp150}" && pwd)
docker build -q -t wavebox-x32 "$repo/tools/wavebox"
mkdir -p "$repo/.local/box/obj" "$repo/.local/ver"
printf '#define WAVEOD_VERSION "%s"\n' "$(cat "$WAVEOD_DIR/VERSION")" > "$repo/.local/ver/waveod_version.h"
docker run --rm -u "$(id -u):$(id -g)" -v "$repo:/w" -v "$WAVEOD_DIR:/waveod:ro" -v "$GP150_DIR:/waveod-gp150:ro" -w /w wavebox-x32 sh -ec '
cc=arm-linux-gnueabihf-gcc cxx=arm-linux-gnueabihf-g++
arch="-march=armv8-a -mtune=cortex-a35 -mfpu=neon-fp-armv8 -mfloat-abi=hard"
def="-DWAVEOD_LINUX -DFLASH_WV_STORE=0xd00000u -DFLASH_WV_STORE_SIZE=0x80000u"
inc="-Isrc -I/waveod-gp150/src -I/waveod/src -I/waveod-gp150/config/gp150 -I/opt/alsa/include -I.local/ver"
obj=.local/box/obj
for f in engine/gp150/fx engine/gp150/reloc engine/gp150/vfx board/gp150/suite board/gp150/bt_suite \
         ui/gp150/gp_app ui/gp150/gp_presets ui/gp150/gp_midi ui/gp150/gp_eq ui/gp150/gp_battery ui/gp150/gp_looper \
         engine/looper dsp/global_eq dsp/biquad fw/globals_default ui/i18n ui/i18n_msgs fw/preset_format fw/preset_default \
         fw/preset_controls fw/wv_store fw/wv_preset fw/crc32 \
         platform/linux/memory platform/linux/flash platform/linux/link net/ws net/midi_ws engine/gp150/box_msgs editor/link editor/lzo platform/linux/audio \
         platform/linux/nam_block platform/linux/ir platform/linux/settings platform/linux/main \
         model/route model/route_prog engine/chain_prog; do
    case $f in                                  # which tree the source is in
    engine/gp150/*|board/gp150/*|ui/gp150/*) d=/waveod-gp150/src ;;
    platform/*) d=src ;;
    *) d=/waveod/src ;;
    esac
    $cc -std=gnu11 -O2 $arch -mthumb $def $inc -Wall -Wno-unused-function -c $d/$f.c -o $obj/$(echo $f | tr / _).o
done
# the effects in C: every fused product written out (tools/wavebox/native checks them against the modules)
for f in src/blocks/gp150/*.c; do
    $cc -std=gnu11 -O3 -ffp-contract=off -fno-math-errno $arch -mthumb -Isrc -I/waveod-gp150/src -I/waveod/src -Wall -Wno-unknown-pragmas -Wno-unused \
        -c $f -o $obj/$(basename $f .c).o
done
n=.local/nam
$cxx -Ofast -std=c++20 -DNAM_SAMPLE_FLOAT -DNAM_ENABLE_A2_FAST -DNDEBUG $arch -I$n/core -I$n/core/Dependencies/eigen \
    -I$n/core/Dependencies/nlohmann -Isrc/platform/linux -c src/platform/linux/nam.cpp -o $obj/nam.o
# every NAM object: the model kinds register themselves in constructors nothing else refers to
cp $n/obj-armhf/*.o $obj/ && rm -f $obj/namhost.o $obj/main_nam.o
# above the addresses the effect modules are linked for
$cxx -static -Wl,-Ttext-segment=0x50000000 $obj/*.o -L/opt/alsa/lib -lasound -lpthread -ldl -lm \
    -o .local/box/wavebox-x32
'
# NAM Full, 64-bit (the waveod-nam image of fxprobe/nambench.sh)
docker run --rm -u "$(id -u):$(id -g)" -v "$repo:/w" -w /w waveod-nam sh -ec '
n=.local/nam
aarch64-linux-gnu-g++ -static -Ofast -std=c++20 -DNAM_SAMPLE_FLOAT -DNAM_ENABLE_A2_FAST -DNDEBUG -mcpu=cortex-a35 \
    -I$n/core -I$n/core/Dependencies/eigen -I$n/core/Dependencies/nlohmann src/platform/linux/nam_helper.cpp \
    $(ls $n/obj-aarch64/*.o | grep -vE "/(main|main_nam|namhost)\.o") -lpthread -o .local/box/waveod-nam
'
ls -l "$repo/.local/box/wavebox-x32" "$repo/.local/box/waveod-nam"
