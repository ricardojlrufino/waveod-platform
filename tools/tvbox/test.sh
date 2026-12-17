#!/bin/sh
# waveod-box under qemu against the panel's protocol code, no sound card (null audio): tools/tvbox/test.sh [script]
# Needs .local/probe (fxprobe/make_ref.py) and .local/box/waveod-box (build.sh); models in .local/nam/*.nam.
set -e
repo=$(cd "$(dirname "$0")/../.." && pwd)
script=${1:-$repo/tools/tvbox/panel.test}
rm -rf "$repo/.local/test" && mkdir -p "$repo/.local/test/nam"
cp "$repo"/.local/nam/*.nam "$repo/.local/test/nam/"
docker run --rm -i -u "$(id -u):$(id -g)" -v "$repo:/w" -w /w waveod-box sh -ec '
gcc -std=gnu11 -O2 -Wall -DPEDAL_UART -Ipanel/src -Ipanel/include -Isrc tools/tvbox/panelcli.c panel/src/pedal.c \
    panel/src/catalog.c -lm -o .local/test/panelcli
timeout 600 .local/test/panelcli - -- qemu-arm-static -cpu max .local/box/waveod-box --data .local/probe \
    --store .local/test/store --nam .local/test/nam --ir .local/irs --card none
' < "$script"
