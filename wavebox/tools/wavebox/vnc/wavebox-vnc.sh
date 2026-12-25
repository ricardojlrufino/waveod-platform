#!/bin/sh
# A web browser on a virtual screen as big as the panel's (480x320), shown over VNC (port 5900) for the panel (ESP32) to
# navigate: the panel turns wavebox-vnc.service on and off ("#vnc on|off" on the serial line, src/platform/linux/settings.c).
# /etc/default/wavebox-vnc may set WIDTH, HEIGHT, URL (the first page), ALLOW (the networks x11vnc lets in).
[ -f /etc/default/wavebox-vnc ] && . /etc/default/wavebox-vnc
W=${WIDTH:-480}
H=${HEIGHT:-320}
URL=${URL:-about:blank}
ALLOW=${ALLOW:-127.,10.,192.168.,172.16.,172.17.,172.18.,172.19.,172.2,172.30.,172.31.}
export DISPLAY=:1 HOME=/var/lib/wavebox-vnc
mkdir -p "$HOME"
Xvfb "$DISPLAY" -screen 0 "${W}x${H}x16" -nolisten tcp &
for i in $(seq 50); do [ -S /tmp/.X11-unix/X1 ] && break; sleep 0.1; done
openbox &
chromium --no-sandbox --user-data-dir="$HOME/chromium" --window-position=0,0 --window-size="$W,$H" --start-maximized \
    --no-first-run --no-default-browser-check --disable-gpu --disable-dev-shm-usage --disable-features=Translate \
    --force-device-scale-factor=1 --password-store=basic --test-type --disable-infobars --disable-session-crashed-bubble "$URL" &
# no password: only the networks above get in, and the service runs only while the panel asks for it
exec x11vnc -display "$DISPLAY" -rfbport 5900 -nopw -forever -shared -noxdamage -noipv6 -allow "$ALLOW" -wait 20 -defer 20 -quiet
