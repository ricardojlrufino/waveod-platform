#!/bin/sh
# verify (armhf, the factory modules against the C) and verify64 (aarch64) in .local/native; then every port under
# qemu. Needs the images of fxprobe (waveod-armhf) and of the NAM build (waveod-nam).
#   ONLY=0700002a build.sh ...      verifies only that port
#   build.sh UnpackedEffects        the folder with NN-MENU/NN-Name/{code.bin,effect.json}
set -e
repo=$(cd "$(dirname "$0")/../../.." && pwd)
WAVEOD_DIR=$(cd "${WAVEOD_DIR:-$repo/../waveod}" && pwd)
GP150_DIR=$(cd "${GP150_DIR:-$repo/../waveod-gp150}" && pwd)
out="$repo/.local/native"
mkdir -p "$out"
# id, init, process of each port; its code.bin as <id>.bin
python3 -I - "$1" "$out" "$repo/src/blocks/gp150" <<'P'
import glob, json, re, shutil, sys
ids = set()
for f in glob.glob(sys.argv[3] + '/*.c'):
    ids |= {int(x, 16) for x in re.findall(r'gp150_\w+ = \{ (0x[0-9a-f]+)u', open(f).read())}
found = {}
for f in glob.glob(sys.argv[1] + '/*/*/effect.json'):
    e = json.load(open(f))
    if int(e['id'], 16) in ids:
        found[int(e['id'], 16)] = (e, f.rsplit('/', 1)[0])
assert found.keys() == ids, 'no module for some port'
with open(sys.argv[2] + '/ports.txt', 'w') as o:
    for i, (e, d) in sorted(found.items()):
        shutil.copy(d + '/code.bin', '%s/%08x.bin' % (sys.argv[2], i))
        print('%08x %s %s' % (i, e['init'], e['process']), file=o)
P
run() { docker run --rm -u "$(id -u):$(id -g)" -v "$repo:/w" -v "$WAVEOD_DIR:/waveod:ro" -v "$GP150_DIR:/waveod-gp150:ro" -w /w "$@"; }
flags="-std=gnu11 -O3 -ffp-contract=off -fno-math-errno -static -Isrc -I/waveod-gp150/src -I/waveod/src -Wall -Wno-unknown-pragmas -Wno-unused"
src="tools/wavebox/native/verify.c $(cd "$repo" && echo src/blocks/gp150/*.c)"
run waveod-armhf arm-linux-gnueabihf-gcc $flags -march=armv8-a -mtune=cortex-a35 -mfpu=neon-fp-armv8 -mfloat-abi=hard \
    -mthumb -Wl,-Ttext-segment=0x50000000 -o .local/native/verify $src
run waveod-nam aarch64-linux-gnu-gcc $flags -mcpu=cortex-a35 -o .local/native/verify64 $src
run -e ONLY="$ONLY" waveod-armhf sh -c 'cd .local/native; bad=0
    while read id init process; do
        [ -z "$ONLY" ] || [ "$id" = "$ONLY" ] || continue
        qemu-arm-static ./verify $id $id.bin $init $process $id.ref || bad=1
        qemu-aarch64-static ./verify64 $id $id.ref || bad=1
    done < ports.txt; exit $bad'
