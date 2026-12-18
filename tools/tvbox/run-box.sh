#!/bin/sh
# On the box: with the audio services stopped (and started again on the way out), panelcli drives waveod-box on the
# GP-150 through a pty, the script on stdin.   run-box.sh [waveod-box options] | run-box.sh panel [options]
cd "$(dirname "$0")"
stopped=
for s in usbsr-web usbsr gpchain-web gpchain; do
    systemctl is-active -q $s && stopped="$stopped $s"
done
trap '[ -z "$stopped" ] || systemctl start $stopped; echo "restarted:$stopped"' EXIT
trap 'exit 1' INT TERM HUP
[ -z "$stopped" ] || systemctl stop $stopped
if [ "$1" = panel ]; then                       # the real panel, until Ctrl-C or kill
    shift
    # waveod.conf, changed by the "waveod" command
    IN=7 OUT=5,6 GANHO=0.3 PERIODOS=3 MOTOR=gp150 CARD=GP150 OUTCARD= OUTFILL=192 AVVOL=80% INGAIN=1 MICVOL= PCMVOL=
    [ -f waveod.conf ] && . ./waveod.conf
    engine="./waveod-box --data data --store data/store --nam nam --ir irs"
    # OpenGP150 effects: no module files, and presets of their own
    [ "$MOTOR" = og ] && engine="./waveod-og --store data/og-store --nam nam"
    # the Momix-Cab comes up with its capture volume at zero; the AV output needs its route
    [ "$CARD" != MomixCab ] || /usr/local/sbin/stv3000-momix.sh "$MICVOL" "$PCMVOL"
    [ "$OUTCARD" != aq222 ] || /usr/local/sbin/stv3000-audio.sh "$AVVOL"
    [ -z "$OUTCARD" ] || engine="$engine --outcard $OUTCARD --outfill $OUTFILL"
    $engine --card "$CARD" --tty /dev/ttyUSB0 --in "$IN" --out "$OUT" --in-gain "$INGAIN" --out-gain "$GANHO" --periods "$PERIODOS" "$@"
else
    ./panelcli - -- ./waveod-box --data data --store data/test-store --nam nam --ir irs "$@"
fi
