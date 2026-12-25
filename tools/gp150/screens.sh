#!/bin/sh
# The pictures of the README, from the PC simulator of the screens (src/ui/gp150/sim_main.c).
#   cmake --build --preset host --target gp150-sim && tools/gp150/screens.sh
# The effects' names and values in them are the simulator's stand-ins: the pedal reads its own from the flash.
set -e
cd "$(dirname "$0")/../.."
out=docs/images/gp150
mkdir -p "$out"

# every picture starts from the factory presets, with a charged battery and some signal on the meters
run() { printf 'battery 4000\ncharge 0\nsoak 120\nmeters 0.3 0.25\ndsp 9\n%b\n' "$1" | build/host/gp150-sim "$out" >/dev/null; }

run 'shot home'
run 'hold\nshot stomp'
run 'hold\nhold\nshot scenes'
run 'edit\nshot edit'
run 'edit\nclick\nclick\nshot models'
run 'edit\nclick\ne0 1\nclick\nshot full'
run 'click\nshot presets'
run 'e0 -2\nclick\nshot menu'
run 'e0 -2\nclick\ne0 1\nclick\nnote 9 2 -3 1101\nshot tuner'
run 'e0 -2\nclick\ne0 3\nclick\nshot controls'
run 'e0 -2\nclick\ne0 5\nclick\nclick\nback\nshot midi'
run 'global\nshot global'
run 'global\ne0 9\nclick\nclick\ne0 2\nclick\ne3 8\ne0 2\nclick\ne3 -12\ne0 2\nclick\ne3 10\nshot eq'
run 'global\ne0 10\nclick\nshot looper'
run 'save\nshot save'
