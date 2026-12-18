#!/bin/sh
# waveod-arm64: the box's app as a 64-bit process with the OpenGP150 effects, in .local/og64. NAM: after
# fxprobe/nambench.sh (.local/nam), and Full by the waveod-nam that build.sh makes. Needs cargo with the
# target (rustup target add aarch64-unknown-linux-gnu), or a toolchain in .local/rustup. The result is GPL-3.0-only.
set -e
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../.." && pwd)
rev=e2f4584
src=$repo/.local/opengp150
[ -d "$src" ] || git clone -q https://github.com/GalangKangin/OpenGP150 "$src"
git -C "$src" checkout -q $rev
mkdir -p "$repo/.local/og64/obj" "$repo/.local/ver"
printf '#define WAVEOD_VERSION "%s"\n' "$(cat "$repo/VERSION")" > "$repo/.local/ver/waveod_version.h"
[ -d "$repo/.local/rustup" ] && export RUSTUP_HOME="$repo/.local/rustup" RUSTUP_TOOLCHAIN=stable
CARGO_TARGET_DIR=$repo/.local/og/target CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_RUSTFLAGS="-Ctarget-cpu=cortex-a35" \
    cargo build -q --release --target aarch64-unknown-linux-gnu --manifest-path "$here/Cargo.toml"
cp "$repo/.local/og/target/aarch64-unknown-linux-gnu/release/libog.a" "$repo/.local/og64/"
docker build -q -t waveod-arm64 "$here"
docker run --rm -u "$(id -u):$(id -g)" -v "$repo:/w" -w /w waveod-arm64 sh -ec '
cc=aarch64-linux-gnu-gcc
def="-DWAVEOD_LINUX -DWAVEOD_OG -DVFX_NATIVE -DFLASH_WV_STORE=0xd00000u -DFLASH_WV_STORE_SIZE=0x80000u"
inc="-Isrc -Iconfig/gp150 -Itools/tvbox/opengp150 -I/opt/alsa/include -I.local/ver"
objs=
for f in board/gp150/vfx board/gp150/suite board/gp150/bt_suite ui/gp150/gp_app ui/gp150/gp_presets ui/i18n \
         ui/i18n_msgs fw/preset_format fw/preset_default fw/preset_controls fw/wv_store fw/wv_preset fw/crc32 \
         platform/linux/flash platform/linux/link platform/linux/audio platform/linux/og_fx platform/linux/a64load platform/linux/ir platform/linux/ir_conv platform/linux/nam_block platform/linux/settings platform/linux/main \
         model/route model/route_prog engine/chain_prog; do
    o=.local/og64/obj/$(basename $f).o
    $cc -std=gnu11 -O2 -mcpu=cortex-a35 $def $inc -Wall -Wno-unused-function -c src/$f.c -o $o
    objs="$objs $o"
done
n=.local/nam
cxx=aarch64-linux-gnu-g++
$cxx -Ofast -std=c++20 -DNAM_SAMPLE_FLOAT -DNAM_ENABLE_A2_FAST -DNDEBUG -mcpu=cortex-a35 -I$n/core \
    -I$n/core/Dependencies/eigen -I$n/core/Dependencies/nlohmann -Isrc/platform/linux -c src/platform/linux/nam.cpp \
    -o .local/og64/obj/nam.o
# every NAM object: the model kinds register themselves in constructors nothing else refers to
$cxx -static -mcpu=cortex-a35 $objs .local/og64/obj/nam.o $(ls $n/obj-aarch64/*.o | grep -vE "/(main|main_nam|namhost)\.o") \
    .local/og64/libog.a -L/opt/alsa/lib -lasound -lpthread -ldl -lm \
    -o .local/og64/waveod-arm64
$cc -static -std=gnu11 -O2 -Wall -mcpu=cortex-a35 -Itools/tvbox/opengp150 tools/tvbox/opengp150/ogbench.c \
    .local/og64/libog.a -o .local/og64/ogbench -lpthread -ldl -lm
'
ls -l "$repo/.local/og64/waveod-arm64"
