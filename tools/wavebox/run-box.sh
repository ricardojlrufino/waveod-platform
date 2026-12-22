#!/bin/sh
# On the box: with the audio services stopped (and started again on the way out), panelcli drives wavebox-x32 on the
# GP-150 through a pty, the script on stdin.   run-box.sh [wavebox-x32 options] | run-box.sh panel [options]
cd "$(dirname "$0")"
stopped=
for s in usbsr-web usbsr gpchain-web gpchain; do
    systemctl is-active -q $s && stopped="$stopped $s"
done
# --no-block: wavebox.service is ordered after usbsr-web, so while it stops, waiting here would hang it for 90 s
trap '[ -z "$stopped" ] || systemctl start --no-block $stopped; echo "restarted:$stopped"' EXIT
trap 'exit 1' INT TERM HUP
[ -z "$stopped" ] || systemctl stop $stopped
if [ "$1" = panel ]; then                       # the real panel, until Ctrl-C or kill
    shift
    # wavebox.conf, changed by the "waveboxctl" command
    IN=7 OUT=5,6 GANHO=0.3 PERIODOS=3 CARD=GP150 AV=also OUTFILL=192 AVVOL=80% AVGAIN=1 INGAIN=1 MICVOL= PCMVOL=
    [ -f wavebox.conf ] && . ./wavebox.conf
    # the effects are the GP-150 modules translated to AArch64: no module files, presets of their own
    engine="./wavebox --store data/vfx-arm64-store --nam nam --ir irs"
    # the Momix-Cab comes up with its capture volume at zero; the AV output needs its route
    [ "$CARD" != MomixCab ] || /usr/local/sbin/stv3000-momix.sh "$MICVOL" "$PCMVOL"
    # the box's AV output (aq222): also = beside the card, only = instead of it
    [ "$AV" = off ] || /usr/local/sbin/stv3000-audio.sh "$AVVOL"
    case "$AV" in
        also) engine="$engine --av aq222 --outfill $OUTFILL --av-gain $AVGAIN" ;;
        only) engine="$engine --outcard aq222 --outfill $OUTFILL --av-gain $AVGAIN"; OUT=1,2 ;;   # the AV has two outputs
    esac
    $engine --card "$CARD" --tty /dev/ttyUSB0 --in "$IN" --out "$OUT" --in-gain "$INGAIN" --out-gain "$GANHO" --periods "$PERIODOS" "$@"
else
    ./panelcli - -- ./wavebox-x32 --data data --store data/test-store --nam nam --ir irs "$@"
fi
