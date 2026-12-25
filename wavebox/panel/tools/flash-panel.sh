#!/bin/sh
# Flashes the panel (ESP32) that is plugged into the wavebox by USB, from the PC, over SSH.
#   tools/flash-panel.sh root@IP              build env cabo and flash it
#   tools/flash-panel.sh root@IP --previous   flash the firmware that was there before
# Writes only the application (0x10000). usbsr-web also opens /dev/ttyUSB0 and "waveboxctl stop" starts it again,
# so it is stopped here: with it running, the writes fail. BAUD=115200 to go slower.
set -eu
box=${1:?usage: flash-panel.sh root@IP [--previous]}
previous=${2:-}
dir=/root/wavebox
quiet="-o LogLevel=ERROR"                       # no login banner
cd "$(dirname "$0")/.."

if [ "$previous" != --previous ]; then
    pio run -e cabo
    scp -q $quiet .pio/build/cabo/firmware.bin "$box:$dir/firmware.new.bin"
    ssh $quiet "$box" "cd $dir && { cmp -s firmware.new.bin firmware.bin || cp firmware.bin firmware.prev.bin; } && mv firmware.new.bin firmware.bin"
    image=firmware.bin
else
    image=firmware.prev.bin
fi

ssh $quiet "$box" sh -s -- "$dir" "$image" "${BAUD:-921600}" <<'BOX'
cd "$1" || exit 1
trap '' PIPE HUP                                # a dropped SSH session must not leave the services stopped
was_running=
pgrep -x 'wavebox' >/dev/null && was_running=1
services=
restore() {
    [ -z "$services" ] || systemctl start $services
    [ -z "$was_running" ] || ./waveboxctl start
}
trap restore EXIT
[ -z "$was_running" ] || ./waveboxctl stop || exit 1
for s in usbsr-web usbsr; do
    systemctl is-active -q $s && services="$services $s"
done
[ -z "$services" ] || systemctl stop $services || exit 1
for try in 1 2 3; do
    python3 esptool-pio/esptool.py --chip esp32 --port /dev/ttyUSB0 --baud "$3" write_flash 0x10000 "$2" > flash.log 2>&1 &&
        { grep -E '^(Wrote|Hash)' flash.log; exit 0; }
    echo "attempt $try failed"; tail -n 3 flash.log; sleep 3
done
exit 1
BOX
