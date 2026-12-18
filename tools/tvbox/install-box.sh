#!/bin/sh
# From the PC: installs waveod on a new box (Debian arm64, ssh key as root) and makes it start on boot.
#   tools/tvbox/install-box.sh root@IP
# Needs: tools/tvbox/build.sh and opengp150/build-box.sh already run (.local/box, .local/og64), .local/nam/MasterOF.nam,
# .local/irs. The audio routing scripts and usbsr come from linux-gp150 (LINUX_GP150=path, default below).
set -eu
box=${1:?usage: install-box.sh root@IP}
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
gp=${LINUX_GP150:-$(dirname "$repo")}
dir=/root/waveod-tvbox
q="-o LogLevel=ERROR"

ssh $q "$box" "mkdir -p $dir/nam $dir/irs"
scp -q $q "$repo/.local/og64/waveod-arm64" "$repo/.local/box/waveod-box" "$repo/.local/box/waveod-nam" \
    "$here/run-box.sh" "$here/waveod" "$here/waveod.conf" "$box:$dir/"
scp -q $q "$repo/.local/nam/MasterOF.nam" "$box:$dir/nam/"
for f in "$repo"/.local/irs/*.wav; do scp -q $q "$f" "$box:$dir/irs/"; done

# usbsr, python3 and alsa-utils (apt), and the AV routing / udev rules / asound.conf of linux-gp150
"$gp/usb-send-return/box-kit/instalar.sh" "${box#*@}"
b=$gp/box-files
scp -q $q "$b"/stv3000-*.sh "$box:/usr/local/sbin/"
scp -q $q "$b"/9*.rules "$box:/etc/udev/rules.d/"
scp -q $q "$b/asound.conf" "$box:/etc/asound.conf"
scp -q $q "$b/stv3000-audio.service" "$here/waveod.service" "$box:/etc/systemd/system/"
scp -q $q "$here/92-waveod-plug.rules" "$box:/etc/udev/rules.d/"

# waveod.service: waveod start at boot (the engine waits for the sound card and the panel, so the order of plugging does not matter)
ssh $q "$box" "cd $dir && chmod +x waveod run-box.sh waveod-* /usr/local/sbin/stv3000-*.sh &&
    sed -i 's/^MOTOR=vfx-gp150/MOTOR=vfx-arm64/' waveod.conf && ln -sf $dir/waveod /usr/local/bin/waveod &&
    udevadm control --reload && systemctl daemon-reload &&
    systemctl enable --now stv3000-audio && systemctl enable usbsr-web && systemctl enable --now waveod &&
    systemctl is-enabled waveod && waveod status"
