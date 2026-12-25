<p align="center"><img src="assets/logo/waveod_logo.png" width="160" alt="waveod"></p>

# waveod

Open guitar effects software: firmware for two multi-effects pedals, and the same effects running on Linux. It started
as [waveOD](https://github.com/zxmarcos/waveod), by Marcos Medeiros, and keeps one code base for all of its targets.

> Unofficial, in development and provided as is. Read the disclaimer of a product before you flash or install it.

## What is here

| Product | Runs on | What it is | Read |
|---|---|---|---|
| **waveOD** | Sonicake Matribox II Pro (QME-200) | Open firmware: its own interface, effect engine and PC app (waveod Studio) | [README.waveod.md](README.waveod.md) |
| **VFX GP-150** | Valeton GP-150 | Alternative firmware: factory effects in a free chain, your IRs, NAM captures and VFX effects | [README.gp150.md](README.gp150.md) |
| **wavebox** | A TV box (Linux, aarch64) with a touch panel | The GP-150's engine as a Linux program | [README.wavebox.md](README.wavebox.md) |
| **waveod-desktop** | An x86-64 Linux PC | waveOD as a PC program, using the PC's sound devices | [docs/desktop.md](docs/desktop.md) |

There are two effect engines. The **waveOD rig** runs on the Matribox and on the desktop; the **GP-150 engine** runs on
the GP-150 and on the wavebox. Presets have the same stored format everywhere, but each engine names its own effects, so
a preset from one family does not find its effects in the other. Details: [docs/targets.md](docs/targets.md).

## How the editor reaches each target

There is one interface ([`studio/ui`](studio/ui)), and every target answers the same protocol (waveOD's group `0xF`).
What changes is how the messages get there and who answers them.

| Target | Who carries the messages | Channel | Engine |
|---|---|---|---|
| Matribox II Pro | Python ([`studio/waveod_studio`](studio/waveod_studio)) | USB MIDI | waveOD rig |
| GP-150 | TypeScript ([`studio/web`](studio/web)) | USB MIDI | GP-150 |
| waveod-desktop | TypeScript | WebSocket | waveOD rig |
| wavebox | TypeScript | WebSocket | GP-150 |

The channel and the engine are independent: the GP-150 and the wavebox share an engine over different channels.

### Matribox II Pro

```
studio/ui  ->  studio/waveod_studio (Python)  ->  USB MIDI  ->  firmware: src/editor/
```

- **Open:** `cd studio && python -m waveod_studio --web`
- **Covers:** everything, firmware update included.

### GP-150

```
studio/ui  ->  studio/web  ->  Web MIDI (USB)  ->  firmware: src/engine/gp150/box_msgs.c
```

- **Open:** `cd studio/ui && npm install && npm run dev`, then `http://localhost:5173/?midi` in Chrome, Edge or
  Opera (Node.js 20+; allow MIDI devices when asked).
- **Covers:** chain, presets, IRs, NAM and VFX.
- The Python app also connects on Linux (`--port GP-150`), but **never use its firmware update or flash copy** on a
  GP-150: they are the Matribox's.

### waveod-desktop

```
studio/ui  ->  studio/web  ->  WebSocket (local)  ->  program: src/editor/ + src/platform/desktop/
```

- **Open:** **Open editor** in the program's window; the program serves the page.
- **Covers:** chain, presets, IRs, NAM, VFX, TONE3000 and the marketplace.

### wavebox

```
studio/ui  ->  studio/web  ->  WebSocket (network)  ->  wavebox: src/net/ws.c -> src/engine/gp150/box_msgs.c
```

- The box is controlled mainly by its touch panel ([`wavebox/panel/`](wavebox/panel)).
- **Open:** start it with `--ws [ADDR:]PORT --ws-origin ORIGIN`, and give the page `?ws=ws://<box>:<port>`. See
  [docs/wavebox/editor.md](docs/wavebox/editor.md).
- **Limit:** the page does not yet tell the box from the desktop, so its IR and NAM tabs and the VFX import are not
  expected to work there. The interface has not been tested against a box.

## waveod-desktop

waveOD running on a PC: the same rig as the pedal (presets, series, parallel and dual chains, lanes, scenes,
modulators), playing through the PC's sound devices. x86-64 Linux only for now.

Needs CMake 3.25+, Ninja, a C compiler, `libasound2-dev`, `libgtk-3-dev` and Node.js 20+.

```sh
git submodule update --init
cmake --preset desktop && cmake --build --preset desktop
(cd studio/ui && npm ci && npm run build:desktop)      # the web editor, into build/desktop/web
build/desktop/waveod-desktop
```

In the program's window:

1. **Audio**: choose the input (where the guitar is) and the output.
2. **Storage**: choose where the presets are kept and the folders of effects, IRs and NAM captures.
3. **Open editor**: opens the web editor in the browser, served to this computer only.

The effects depend on the sample rate chosen when the preset store is made: 48 kHz uses the GP-150's `.vfx` effects,
44.1 kHz the C ports of the Matribox's and waveOD's own blocks. Effect files from a manufacturer are not part of this
repository. All the options: [docs/desktop.md](docs/desktop.md).

## Where the code is

| Folder | What |
|---|---|
| `src/` | the firmware and the engines; `src/platform/` for the Linux builds |
| `studio/ui/` | the editor's interface, used by the web editor and by waveod Studio |
| `studio/web/` | the editor protocol in TypeScript: Web MIDI, WebSocket and the file formats |
| `studio/waveod_studio/` | waveod Studio, the Python PC app for the Matribox |
| `wavebox/panel/` | the touch panel of the wavebox |
| `tools/` | build, flashing, emulators and tests |
| `docs/` | the documentation |

## Licence and credits

MIT ([LICENSE](LICENSE)); parts that come from others keep their own terms ([THIRD_PARTY.md](THIRD_PARTY.md)). Based on
**waveOD** by Marcos Medeiros. Not affiliated with or endorsed by Valeton or Sonicake.
