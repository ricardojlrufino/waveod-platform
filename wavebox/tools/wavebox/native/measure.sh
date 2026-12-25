#!/bin/sh
# From the PC: chains timed on the box at the audio's pace (20 s each), with the factory modules (WAVEOD_NATIVE=0) and
# with the C ports, and the hash of each one's audio. After ../fxprobe/build.sh. Runs beside a running wavebox-x32, on
# CPU 1.      measure.sh root@BOX
set -e
box=${1:?usage: measure.sh root@BOX}
repo=$(cd "$(dirname "$0")/../../.." && pwd)
dir=$(ssh -o LogLevel=ERROR "$box" 'mktemp -d /tmp/measure.XXXXXX')
trap 'ssh -o LogLevel=ERROR "$box" "rm -rf $dir"' EXIT
scp -q -o LogLevel=ERROR "$repo/.local/probe/fxprobe" "$repo/.local/probe/library.bin" "$repo/.local/probe/cabs.bin" "$box:$dir/"
ssh -o LogLevel=ERROR "$box" "cd $dir
    echo \$\$ > /sys/fs/cgroup/cgroup.procs 2>/dev/null || echo \$\$ > /sys/fs/cgroup/cpu/cgroup.procs
    for chain in 4:0700002a 4:0700002b 4:0700002c 4:0700002d 4:0700002e 4:0700002f 4:07000030 4:07000035 4:0700004e \
                 '4:0700002f 4:0700002f' \
                 '2:03000000 4:0700002f 6:0 8:04000001 9:0b000000 10:0c000001'; do
        echo \"== \$chain\"
        for native in 0 1; do
            echo \"-- WAVEOD_NATIVE=\$native\"
            WAVEOD_NATIVE=\$native taskset -c 1 ./fxprobe . chain \$chain
        done
    done"
