# VFX GP-150 firmware

**Alternative firmware for the Valeton GP-150**, built on [waveOD](https://github.com/zxmarcos/waveod) by Marcos
Medeiros: its own interface and engine on the hardware you already own, with effects read from the factory library.

> Unofficial, **in development** and provided as is: not everything here has been verified on the pedal.
> Read the [disclaimer](#disclaimer) before you flash it.

<p align="center">
  <img src="docs/images/gp150/home.png" width="320" alt="Playing a preset">
  <img src="docs/images/gp150/edit.png" width="320" alt="Editing the chain">
</p>

## What the GP-150 build offers

- The **factory effects**, read from the pedal's own library, in a **free chain** of 12 places.
- **240 presets** with four scenes each, preset or stomp footswitches.
- **Your IRs and NAM captures** (A2-Lite), 20 slots of each, [sent from the computer](docs/gp150/user_slots.md).
- **USB audio** at 48 kHz, with a [USB loop](docs/gp150/usb_loop.md) to run the computer as an effects loop.
- **MIDI** control links.
- **Tuner and global EQ**, Bluetooth.
- **[New effects installed by you](#installing-new-effects-vfx)** (VFX).

## Not tested yet

These are in the firmware but **have not been tested**:

- **Expression pedal and external footswitch** links.
- **Looper**.

## Editing from the browser

A web page edits the pedal over the same USB cable (Web MIDI: Chrome, Edge or Opera).

```sh
cd ../wavebox-web && npm ci && npm run dev      # then open http://localhost:5173/
```

- **Chain**: effects (swap, add, remove, move, switch on and off), parameters, routing and saving.
- **Presets**: rename, move, copy, delete, export and import.
- **IRs and NAM captures**: send `.wav` and `.nam` (A2-Lite) files to the 20 slots of each.
- **VFX**: send `.vfx` files with a GP-150 build; the pedal restarts to list them.
- Not yet: level meters, global settings, deleting a slot, editing over Bluetooth.
- `/?midi=NAME` picks a port whose name is not "GP-150"; `/?demo` shows the interface without a pedal.
- Without the pedal: [on the graphical emulator](docs/gp150/README.md#the-web-editor-on-the-emulator).

Published at https://ricardojlrufino.github.io/waveod-studio-web/, also as a ZIP. It needs a firmware with the messages below.

On the pedal, over USB (2026-12-25), most commands worked, and so did installing an effect from ToneFX Hub. Sending IRs and NAM
captures was not reported apart, and is known to work in the emulator only.

The messages are those of waveOD's editor ([docs/wavebox/editor.md](../wavebox/docs/wavebox/editor.md), group `0xF`), beside the
VFX specification's on the same port.

## Installing new effects (VFX)

Besides the factory effects, the pedal accepts new ones in the VFX format, with no reflashing: they appear in their
block's list, after the factory's of the same type.

| You want to | Go to |
|---|---|
| **Install effects** | [ToneFX Hub](https://tonefx-hub.com/), the project's site |
| **Read the specification** | [vfx-guitar-plugin-spec](https://github.com/ricardojlrufino/vfx-guitar-plugin-spec) |
| **Create new effects** | [tonefx-vfx-effects-sdk](https://github.com/ricardojlrufino/tonefx-vfx-effects-sdk) |

- There are 150 slots; restart the pedal after installing. Unsaved changes to the preset are lost.
- **If an effect hangs the pedal**, turn it on holding **BACK**: the installed effects are left out, and you can write
  over the bad one.
- An effect is native code running without isolation: only install what you trust. The VFX specification is in alpha.

How this firmware handles them: [docs/gp150/vfx.md](docs/gp150/vfx.md).

## Not working yet

This project comes from waveOD, made for another pedal (Sonicake Matribox II Pro). These parts of it **do not work
on the GP-150 for now**:

- **waveod Studio**, the PC app: use the [web editor](#editing-from-the-browser). On Linux it connects with
  `--port GP-150`, but **never use its firmware update or flash copy** on a GP-150: they are the Matribox's.
- waveOD's **Pitch and polyphony** effects.
- waveOD's **Circuit blocks**.
- waveOD's **Modulation blocks**.

## Screens

| | |
|:---:|:---:|
| <img src="docs/images/gp150/stomp.png" width="320" alt="Stomp mode"><br>Stomp mode | <img src="docs/images/gp150/presets.png" width="320" alt="Preset list"><br>Preset list |
| <img src="docs/images/gp150/models.png" width="320" alt="Choosing an effect"><br>Choosing an effect | <img src="docs/images/gp150/full.png" width="320" alt="All the values of a block"><br>All the values of a block |
| <img src="docs/images/gp150/menu.png" width="320" alt="Menu"><br>Menu | <img src="docs/images/gp150/controls.png" width="320" alt="Stomp switches"><br>Stomp switches |
| <img src="docs/images/gp150/tuner.png" width="320" alt="Tuner"><br>Tuner | <img src="docs/images/gp150/looper.png" width="320" alt="Looper"><br>Looper (not tested yet) |
| <img src="docs/images/gp150/global.png" width="320" alt="Global settings"><br>Global settings | <img src="docs/images/gp150/eq.png" width="320" alt="Global EQ"><br>Global EQ |
| <img src="docs/images/gp150/midi.png" width="320" alt="Control links"><br>Control links | <img src="docs/images/gp150/save.png" width="320" alt="Saving a preset"><br>Saving a preset |

The pictures come from the PC simulator of the screens (`tools/gp150/screens.sh`); the effects' names and values
in them are stand-ins.

## Building

Needs CMake 3.25+, Ninja, Python 3, the [Arm Toolchain for Embedded](https://github.com/arm/arm-toolchain) for the
firmware (set `ATFE_ROOT`) and clang for the PC build. Fetch the submodules with `git submodule update --init`.

```sh
cmake --preset fw   && cmake --build --preset fw --target gp150-min      # the firmware: build/fw/gp150-min.elf
cmake --preset host && cmake --build --preset host --target gp150-sim    # the screens on the PC
```

To pack and flash it, follow [docs/gp150/README.md](docs/gp150/README.md), which also lists the factory files you
have to supply. The rest of the documentation is in [docs/gp150](docs/gp150/README.md).

## Disclaimer

This is an independent, open-source project, **provided as is, without warranty of any kind** (see
[LICENSE](../waveod/LICENSE)). The authors are not responsible for any damage to your equipment, loss of data or other harm.
You install and use it at your own risk. Back up your presets and keep the manufacturer's firmware at hand before
flashing. Not affiliated with or endorsed by Valeton; installing it may affect the manufacturer's warranty.

## Licence and credits

MIT ([LICENSE](../waveod/LICENSE)); parts that come from others keep their own terms ([THIRD_PARTY.md](../waveod/THIRD_PARTY.md)).
Based on **waveOD** by Marcos Medeiros; interface drawn with **LVGL**; captures in the **Neural Amp Modeler** format.
