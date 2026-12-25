#!/bin/sh
# namtest (linux-gp150/scripts/namhost) for armhf and aarch64, static, from .local/nam/core (the box's copy of
# NeuralAmpModelerCore, with its NEON 8x8 kernel): the same sources in both, to compare on the box.
#   nambench.sh /path/to/linux-gp150/scripts/namhost
set -e
repo=$(cd "$(dirname "$0")/../../.." && pwd)
docker build -q -t waveod-nam -f "$repo/tools/wavebox/fxprobe/Dockerfile.nam" "$repo/tools/wavebox/fxprobe"
docker run --rm -u "$(id -u):$(id -g)" -v "$repo:/w" -v "$1:/namhost:ro" -w /w/.local/nam waveod-nam sh -ec '
for t in armhf aarch64; do
    case $t in
    armhf) cc=arm-linux-gnueabihf; flags="-march=armv8-a -mtune=cortex-a35 -mfpu=neon-fp-armv8 -mfloat-abi=hard" ;;
    aarch64) cc=aarch64-linux-gnu; flags="-mcpu=cortex-a35" ;;
    esac
    fl="-Ofast -std=c++20 -DNAM_SAMPLE_FLOAT -DNAM_ENABLE_A2_FAST -DNDEBUG $flags -Icore -Icore/Dependencies/eigen -Icore/Dependencies/nlohmann -I/namhost"
    mkdir -p obj-$t
    ls core/NAM/*.cpp core/NAM/wavenet/*.cpp /namhost/namhost.cpp |
        xargs -P 6 -I{} sh -c "$cc-g++ $fl -c {} -o obj-$t/\$(basename {} .cpp).o"
    $cc-gcc -O2 $flags -I/namhost -c /namhost/namtest.c -o obj-$t/main.o
    $cc-g++ -static obj-$t/*.o -o namtest-$t -lm
done
python3 -c "
import math, struct
x = [0.3 * math.sin(2 * math.pi * 220 * i / 48000) for i in range(48000 * 20)]
open(\"in.f32\", \"wb\").write(struct.pack(\"<%df\" % len(x), *x))
"
'
ls -l "$repo/.local/nam"/namtest-*
