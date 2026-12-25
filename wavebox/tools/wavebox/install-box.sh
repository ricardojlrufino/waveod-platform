#!/bin/sh
# From the PC: installs wavebox on a new box (Debian arm64, ssh key as root) and makes it start on boot.
#   tools/wavebox/install-box.sh root@IP
# Needs: tools/wavebox/build.sh and arm64/build-box.sh already run (.local/box, .local/arm64), .local/nam/MasterOF.nam,
# .local/irs. The audio routing scripts and usbsr come from linux-gp150 (LINUX_GP150=path, default below).
set -eu
box=${1:?usage: install-box.sh root@IP}
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
gp150=${GP150_DIR:-$repo/../waveod-gp150}
gp=${LINUX_GP150:-$(dirname "$(dirname "$repo")")}
dir=/root/wavebox
q="-o LogLevel=ERROR"

# the names before wavebox (waveod service, /root/waveod-tvbox, the waveod command): stopped and moved out of the way
ssh $q "$box" "systemctl disable --now waveod 2>/dev/null; rm -f /etc/systemd/system/waveod.service /etc/udev/rules.d/92-waveod-plug.rules /usr/local/bin/waveod;
    [ -d /root/waveod-tvbox ] && [ ! -d $dir ] && mv /root/waveod-tvbox $dir; mkdir -p $dir/nam $dir/irs; true"
scp -q $q "$repo/.local/arm64/wavebox" "$repo/.local/box/waveod-nam" \
    "$here/run-box.sh" "$here/waveboxctl" "$here/wavebox.conf" "$box:$dir/"
scp -q $q "$repo/.local/nam/MasterOF.nam" "$box:$dir/nam/"
for f in "$repo"/.local/irs/*.wav; do scp -q $q "$f" "$box:$dir/irs/"; done
# The GP-150 factory effects translated to 64 bits (tools/wavebox/a64pack.py): a release asset, not kept in the repository.
# wavebox lists the *.va64 of vfx-a64 beside it. VFX_A64_URL: where to get the zip (a file path works too; empty = skip),
# VFX_A64_SHA256: its checksum (empty = not checked). Downloaded once to the cache folder.
url=${VFX_A64_URL-https://github.com/ricardojlrufino/vfx-firmware/releases/download/gp150-aarch64/gp150-effects-a64-vfx.zip}
sha=${VFX_A64_SHA256-3b635c4ebd10598f2b55cd8d83e5503518cdc8b46168a5f1deeb9dddc73c7935}
if [ -n "$url" ]; then
    zip=$url
    if [ ! -f "$url" ]; then
        zip=${XDG_CACHE_HOME:-$HOME/.cache}/waveod/$(basename "$url")
        if [ ! -f "$zip" ] || { [ -n "$sha" ] && [ "$(sha256sum "$zip" | cut -d' ' -f1)" != "$sha" ]; }; then
            mkdir -p "$(dirname "$zip")"
            curl -fL --progress-bar -o "$zip.part" "$url" && mv "$zip.part" "$zip" || { echo "no download of $url" >&2; exit 1; }
        fi
    fi
    if [ -n "$sha" ] && [ "$(sha256sum "$zip" | cut -d' ' -f1)" != "$sha" ]; then
        echo "$zip: the checksum is not $sha" >&2; exit 1
    fi
    tmp=$(mktemp -d)
    unzip -q -o "$zip" 'va64/*' -d "$tmp"
    ssh $q "$box" "mkdir -p $dir/vfx-a64"
    scp -q $q "$tmp"/va64/*.va64 "$box:$dir/vfx-a64/"
    rm -rf "$tmp"
fi

# The panel's browser (tools/wavebox/vnc): Xvfb, x11vnc and Chromium on a virtual screen, turned on by the panel. Off: not usable yet, and the
# panel has no button for it (VNC_ON in wavebox/panel/src/ui_vnc.h). To install it: WAVEOD_VNC=1
if [ "${WAVEOD_VNC-0}" = 1 ]; then
    scp -q $q "$here/vnc/wavebox-vnc.sh" "$box:/usr/local/sbin/"
    scp -q $q "$here/vnc/wavebox-vnc.service" "$box:/etc/systemd/system/"
    ssh $q "$box" "chmod +x /usr/local/sbin/wavebox-vnc.sh; DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends xvfb x11vnc chromium openbox fonts-dejavu-core >/dev/null && systemctl daemon-reload"
fi

# usbsr, python3 and alsa-utils (apt), and the AV routing / udev rules / asound.conf of linux-gp150
"$gp/usb-send-return/box-kit/instalar.sh" "${box#*@}"
# the converter of GP-150 effects to aarch64 (a64xlate.py): capstone to read the Thumb-2, binutils for the assembler
ssh $q "$box" "DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends python3-capstone binutils >/dev/null"
# wavebox converts the GP-150 effects the panel installs (container gp150) with these, at its start (a64/a64convert.py)
ssh $q "$box" "mkdir -p $dir/a64/core"
scp -q $q "$here"/a64convert.py "$here"/a64pack.py "$here"/a64xlate.py "$box:$dir/a64/"
scp -q $q "$gp150"/tools/gp150/core/library.py "$gp150"/tools/gp150/core/__init__.py "$box:$dir/a64/core/"
b=$gp/box-files
scp -q $q "$b"/stv3000-*.sh "$box:/usr/local/sbin/"
scp -q $q "$b"/9*.rules "$box:/etc/udev/rules.d/"
scp -q $q "$b/asound.conf" "$box:/etc/asound.conf"
scp -q $q "$b/stv3000-audio.service" "$here/wavebox.service" "$box:/etc/systemd/system/"
scp -q $q "$here/92-wavebox-plug.rules" "$box:/etc/udev/rules.d/"
# wavebox-boot.service: the first line in the kernel log, before sysinit (dmesg: "wavebox: boot: userspace started")
scp -q $q "$here/wavebox-boot.service" "$box:/etc/systemd/system/"
ssh $q "$box" "systemctl daemon-reload && systemctl enable wavebox-boot"

# wavebox.service: waveboxctl start at boot (the engine waits for the sound card and the panel, so the order of plugging does not matter)
ssh $q "$box" "cd $dir && chmod +x waveboxctl run-box.sh wavebox waveod-nam /usr/local/sbin/stv3000-*.sh &&
    udevadm control --reload && systemctl daemon-reload &&
    systemctl enable --now stv3000-audio && systemctl enable usbsr-web && systemctl enable --now wavebox &&
    systemctl is-enabled wavebox && waveboxctl status"
