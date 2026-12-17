#!/bin/sh
# Phase 0 on the box, on the test kernel: bit-exact effects, chain time, NAM time. Stops the audio services while it
# runs and starts again those that were running. From the PC: bench.sh root@IP   (after fxprobe/build.sh, make_ref.py, nambench.sh)
set -e
box=${1:?usage: bench.sh root@IP}
repo=$(cd "$(dirname "$0")/../.." && pwd)
ssh "$box" mkdir -p /root/waveod-tvbox
scp -q "$repo"/.local/probe/fxprobe "$repo"/.local/probe/library.bin "$repo"/.local/probe/cabs.bin \
    "$repo"/.local/probe/ref.bin "$repo"/.local/nam/namtest-armhf "$repo"/.local/nam/namtest-aarch64 \
    "$repo"/.local/nam/MasterOF.nam "$repo"/.local/nam/in.f32 "$box:/root/waveod-tvbox/"
ssh "$box" sh -s <<'BOX' | tee "$repo/.local/bench.log"
cd /root/waveod-tvbox
on=""
for s in usbsr-web usbsr gpchain-web gpchain; do systemctl is-active -q $s && on="$on $s"; done
[ -z "$on" ] || { systemctl stop $on; trap "systemctl start $on" EXIT; }
echo $$ > /sys/fs/cgroup/cgroup.procs          # real time is only given in the root cgroup
uname -r
echo "== effects, bit by bit against the emulator"
taskset -c 3 ./fxprobe . | tail -20
echo "== chain of 8 (the one gpchain measured: 474 us)"
taskset -c 3 ./fxprobe . chain 0:00000000 2:03000014 4:0700002f 6:0 7:01000035 8:04000002 9:0b00001d 10:0c000012
echo "== 12 blocks, the dearest models (above the pedal's cost limit)"
taskset -c 3 ./fxprobe . chain 0:00000000 1:01000049 2:03000014 2:03000014 4:0700002c 5:0000001b 6:0 7:01000035 \
    8:04000030 9:0b00001d 10:0c000012 11:06000003
for a in armhf aarch64; do
    for slim in 0 1; do
        echo "== NAM $a, submodel $slim (0 lite, 1 full)"
        taskset -c 3 ./namtest-$a MasterOF.nam $slim in.f32 out-$a-$slim.f32
        sleep 2
    done
done
echo "== the two builds give the same sound (error to signal ratio)"
python3 - <<'PY'
import array
for slim in (0, 1):
    a, b = (array.array("f", open("out-%s-%d.f32" % (t, slim), "rb").read()) for t in ("armhf", "aarch64"))
    print(slim, "ESR %.2g" % (sum((x - y) ** 2 for x, y in zip(a, b)) / sum(y * y for y in b)))
PY
BOX
