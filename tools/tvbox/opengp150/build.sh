#!/bin/sh
# libog.a and ogbench for armhf in .local/og. Needs cargo with the Thumb NEON target (rustup target add
# thumbv7neon-unknown-linux-gnueabihf) and the waveod-armhf image (../fxprobe/build.sh). OpenGP150 is GPL-3.0-only: its
# source is cloned into .local and stays out of this repository.
set -e
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../.." && pwd)
rev=e2f4584
src=$repo/.local/opengp150
[ -d "$src" ] || git clone -q https://github.com/GalangKangin/OpenGP150 "$src"
git -C "$src" checkout -q $rev
mkdir -p "$repo/.local/og"
# a toolchain of its own in .local, when there is one (the system disk may not have room for the target)
[ -d "$repo/.local/rustup" ] && export RUSTUP_HOME="$repo/.local/rustup" RUSTUP_TOOLCHAIN=stable
CARGO_TARGET_DIR=$repo/.local/og/target \
CARGO_TARGET_THUMBV7NEON_UNKNOWN_LINUX_GNUEABIHF_RUSTFLAGS="-Ctarget-cpu=cortex-a35" \
    cargo build -q --release --target thumbv7neon-unknown-linux-gnueabihf --manifest-path "$here/Cargo.toml"
cp "$repo/.local/og/target/thumbv7neon-unknown-linux-gnueabihf/release/libog.a" "$repo/.local/og/"
docker run --rm -u "$(id -u):$(id -g)" -v "$repo:/w" -w /w waveod-armhf arm-linux-gnueabihf-gcc -static -std=gnu11 -O2 \
    -Wall -march=armv8-a -mfpu=neon-fp-armv8 -mfloat-abi=hard -Itools/tvbox/opengp150 tools/tvbox/opengp150/ogbench.c \
    .local/og/libog.a -o .local/og/ogbench -lpthread -ldl -lm
