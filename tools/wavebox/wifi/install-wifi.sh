#!/bin/sh
# From the PC: the box's Wi-Fi for good. After ../kernel/modules-mainline.sh.   install-wifi.sh root@IP
# Off again: systemctl disable wavebox-wifi, on the box.
set -e
box=${1:?usage: install-wifi.sh root@IP}
here=$(cd "$(dirname "$0")" && pwd)
out=$here/../../../.local/kernel-mainline/out
q="-o LogLevel=ERROR"
dir=$(ssh $q "$box" 'mktemp -d /run/wifi.XXXXXX')
scp -q $q "$out/aml_sdio.ko" "$out/vlsicomm.ko" "$here/wavebox-wifi" "$here/wavebox-wifi.service" "$box:$dir/"
ssh $q "$box" sh -s "$dir" <<'BOX'
set -e
rel=$(uname -r)
for m in aml_sdio vlsicomm; do
    case "$(modinfo -F vermagic "$1/$m.ko")" in "$rel "*) ;; *) echo "$m.ko is not for the kernel $rel"; exit 1 ;; esac
done
mkdir -p "/lib/modules/$rel/extra" /var/lib
cp "$1/aml_sdio.ko" "$1/vlsicomm.ko" "/lib/modules/$rel/extra/"
depmod "$rel"
[ -e /lib/firmware/aml ] || ln -s w1 /lib/firmware/aml          # the driver asks for aml/, the image has w1/
install -m 755 "$1/wavebox-wifi" /usr/local/sbin/wavebox-wifi
install -m 644 "$1/wavebox-wifi.service" /etc/systemd/system/
link=/etc/systemd/network/10-wavebox-wlan0.link                 # the driver makes up a new MAC at each boot (and so a new IP)
if [ ! -e "$link" ]; then
    mac=$(cat /sys/class/net/wlan0/address 2>/dev/null) || mac=00:01:02:$(od -An -N3 -tx1 /dev/urandom | sed 's/^ //; s/ /:/g')
    printf '[Match]\nOriginalName=wlan0\n\n[Link]\nMACAddressPolicy=none\nMACAddress=%s\n' "$mac" > "$link"
fi
mkdir -p /etc/systemd/system/wpa_supplicant@wlan0.service.d
printf '[Service]\nUMask=0077\n' > /etc/systemd/system/wpa_supplicant@wlan0.service.d/umask.conf    # it holds the passwords
conf=/etc/wpa_supplicant/wpa_supplicant-wlan0.conf
if [ ! -e "$conf" ]; then                   # a link of the image to a file that is not there
    [ ! -L "$conf" ] || rm "$conf"
    (umask 077; printf 'ctrl_interface=DIR=/run/wpa_supplicant GROUP=netdev\nupdate_config=1\n' > "$conf")
fi
rm -r "$1"
systemctl daemon-reload
systemctl enable -q wavebox-wifi
sync
echo "installed for $rel"
BOX
