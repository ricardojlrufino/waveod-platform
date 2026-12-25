#!/bin/sh
# wavebox: the box's app as a 64-bit process (the engine vfx-arm64), in .local/arm64. NAM: after fxprobe/nambench.sh
# (.local/nam), and Full by the waveod-nam that build.sh makes. The effects are not in it: the records of the target
# vfx-arm64 (tools/wavebox/a64pack.py) are loaded at run time, from the store and from the vfx-a64 folder.
# The other trees: WAVEOD_DIR and GP150_DIR, else ../waveod and ../waveod-gp150 beside wavebox/.
set -e
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../.." && pwd)
WAVEOD_DIR=$(cd "${WAVEOD_DIR:-$repo/../waveod}" && pwd)
GP150_DIR=$(cd "${GP150_DIR:-$repo/../waveod-gp150}" && pwd)
mkdir -p "$repo/.local/arm64/obj" "$repo/.local/ver"
printf '#define WAVEOD_VERSION "%s"\n' "$(cat "$WAVEOD_DIR/VERSION")" > "$repo/.local/ver/waveod_version.h"
docker build -q -t wavebox "$here"
docker run --rm -u "$(id -u):$(id -g)" -v "$repo:/w" -v "$WAVEOD_DIR:/waveod:ro" -v "$GP150_DIR:/waveod-gp150:ro" -w /w wavebox sh -ec '
cc=aarch64-linux-gnu-gcc
def="-DWAVEOD_LINUX -DWAVEOD_A64 -DVFX_NATIVE -DFLASH_WV_STORE=0xd00000u -DFLASH_WV_STORE_SIZE=0x80000u"
inc="-Isrc -I/waveod-gp150/src -I/waveod/src -I/waveod-gp150/config/gp150 -I/opt/alsa/include -I.local/ver"
objs=
for f in engine/gp150/vfx board/gp150/suite board/gp150/bt_suite ui/gp150/gp_app ui/gp150/gp_presets ui/gp150/gp_midi ui/gp150/gp_eq ui/gp150/gp_battery ui/gp150/gp_looper \
         engine/looper dsp/global_eq dsp/biquad fw/globals_default ui/i18n \
         ui/i18n_msgs fw/preset_format fw/preset_default fw/preset_controls fw/wv_store fw/wv_preset fw/crc32 \
         platform/linux/flash platform/linux/link net/ws net/midi_ws engine/gp150/box_msgs editor/link editor/lzo platform/linux/audio platform/linux/a64_fx platform/linux/a64load platform/linux/ir platform/linux/ir_conv platform/linux/nam_block platform/linux/settings platform/linux/main \
         model/route model/route_prog engine/chain_prog engine/cabir engine/cabmic engine/cabmic_tables dsp/rfft; do
    o=.local/arm64/obj/$(echo $f | tr / _).o
    case $f in                                  # which tree the source is in
    engine/gp150/*|board/gp150/*|ui/gp150/*) d=/waveod-gp150/src ;;
    platform/linux/a64load) d=/waveod/src ;;
    platform/*) d=src ;;
    *) d=/waveod/src ;;
    esac
    $cc -std=gnu11 -O2 -mcpu=cortex-a35 $def $inc -Wall -Wno-unused-function -c $d/$f.c -o $o
    objs="$objs $o"
done
n=.local/nam
cxx=aarch64-linux-gnu-g++
$cxx -Ofast -std=c++20 -DNAM_SAMPLE_FLOAT -DNAM_ENABLE_A2_FAST -DNDEBUG -mcpu=cortex-a35 -I$n/core \
    -I$n/core/Dependencies/eigen -I$n/core/Dependencies/nlohmann -Isrc/platform/linux -c src/platform/linux/nam.cpp \
    -o .local/arm64/obj/nam.o
# every NAM object: the model kinds register themselves in constructors nothing else refers to
$cxx -static -mcpu=cortex-a35 $objs .local/arm64/obj/nam.o $(ls $n/obj-aarch64/*.o | grep -vE "/(main|main_nam|namhost)\.o") \
    -L/opt/alsa/lib -lasound -lpthread -ldl -lm \
    -o .local/arm64/wavebox
'
ls -l "$repo/.local/arm64/wavebox"
