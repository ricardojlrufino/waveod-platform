# Targets: what each one runs, where its effects come from, what its presets are

This repository builds four targets. They are **two families**, each with its own engine, not four architectures.

```
waveOD family (the "rig")            GP-150 family (the "gp150" engine)
  1. Matribox II Pro (QME-200)         3. Valeton GP-150
  4. waveod-desktop                    2. wavebox (runs the GP-150's engine)
```

## Where each one runs

| | 1. Matribox | 4. Desktop | 3. GP-150 | 2. Wavebox |
|---|---|---|---|---|
| Hardware | Cortex-M7, firmware | x86-64 Linux PC | Cortex-M7, firmware | aarch64 Linux box |
| Audio | 44.1 kHz | 48 kHz (GP-150 effects) or 44.1 kHz, per store | 48 kHz | 48 kHz |
| Chain | `engine/chain.c` | `engine/chain.c` | `engine/gp150/fx.c` | `engine/gp150/fx.c` (32-bit) or `platform/linux/a64_fx.c` (64-bit) |
| Presets | `model/rig.c` | `model/rig.c` | `ui/gp150/gp_presets.c` | `ui/gp150/gp_presets.c` |
| Editor | waveOD protocol (USB) | waveOD protocol (WebSocket) | waveOD group 0xF and the Valeton Suite's protocol (USB) | waveOD group 0xF with the box's own messages (`docs/wavebox/editor.md`) |
| Build (from) | `cmake --preset fw` (`waveod/`) | `cmake --preset desktop` (`wavebox-desktop/`) | `cmake --preset fw` (`waveod-gp150/`) | `tools/wavebox/build.sh` (32-bit), `tools/wavebox/arm64/build-box.sh` (64-bit) (`wavebox/`) |

The wavebox has **two binaries**: `wavebox-x32` (armhf, runs the factory modules as they are) and `wavebox` (64-bit, runs
them translated to aarch64).

`waveod-sim` and `gp150-sim` are PC simulators of the two firmwares, for development. They are not targets.

## Where the effects come from

| | 1. Matribox | 4. Desktop | 3. GP-150 | 2. `wavebox-x32` | 2. `wavebox` |
|---|---|---|---|---|---|
| Factory effects | ARM modules in flash | 44.1 kHz: their C ports (`blocks/*/`) | GP-150 modules in flash | the same modules, plus C ports (`blocks/gp150`) | the modules translated to aarch64 |
| waveOD's blocks | 9 built in, the rest as modules | 44.1 kHz: all built in | no | no | no |
| `.vfx` effects | no | 48 kHz: `vfx-x86_64` builds | `gp150` builds | `gp150` builds | `vfx-arm64` builds (converts `gp150` ones) |
| NAM | A2-Lite, sent by the editor | A2-Lite, sent by the editor | A2-Lite, 20 slots, sent from the computer | `.nam` files, Lite and Full | `.nam` files, Lite and Full |
| IR | sent by the editor | sent by the editor, factory cabinets of the Matribox (44.1 kHz) or of the GP-150 (48 kHz) | factory cabinets, and 20 user IRs sent from the computer | `.wav` files | `.wav` files |

A `.vfx` file is built per target of the `tonefx-vfx-effects-sdk`; a build for one CPU does not run on another.

## Presets

The stored format is **the same in all four** (`fw/wv_preset.c`). What differs:

- **Who reads it.** The rig handles everything in it (lanes, controls, modulators). `gp_presets` is the reduced version: it
  has the chain, the routing and the scenes, and drops lanes, controls and modulators.
- **Which effects it names.** A preset stores each effect's identifier, and the Matribox's and the GP-150's differ. A
  preset from one family loads in the other, but its effects are not found there.
- **A missing effect.** The rig keeps a missing waveOD effect (and, on the desktop, a missing `.vfx`) in its place, shown
  as missing and passing the signal. A missing effect of the maker's falls back to the first one of its menu.

## What the families share

- the preset format (`fw/preset_format.c`, `fw/wv_preset.c`)
- the routing (`model/route.c`, `model/route_prog.c`, `engine/chain_prog.c`)
- the editor's transport (`editor/link.c`, `editor/lzo.c`)
- the WebSocket server (`net/ws.c`), in the wavebox and the desktop
