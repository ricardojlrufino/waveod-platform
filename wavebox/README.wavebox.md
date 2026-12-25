# wavebox and waveod-desktop

waveOD as a Linux program. Both builds keep presets in waveOD's format and are edited with waveOD's editor protocol
(group `0xF`).

| | wavebox | waveod-desktop |
|---|---|---|
| Runs on | a TV box (Amlogic S905W2, 4 x Cortex-A35, Debian) | an x86-64 Linux PC |
| Engine | the GP-150's effects, as VFX records loaded at run time | waveOD's rig |
| Controlled by | a WT32-SC01 touch panel (serial cable) or a web page (WebSocket) | a web page (WebSocket) |
| Sound | a USB sound card, such as a GP-150 | the PC's sound devices |

## wavebox

From `wavebox/`, with `waveod` and `waveod-gp150` beside it (`WAVEOD_DIR`, `GP150_DIR` elsewhere):

    tools/wavebox/fxprobe/nambench.sh <namhost folder>   # once: the NAM sources and objects, in .local/nam
    tools/wavebox/arm64/build-box.sh                     # .local/arm64/wavebox (needs Docker)
    tools/wavebox/test.sh                                # under qemu, driven by the panel's own code
    (cd panel && pio run -e cabo)                        # the panel's firmware

`tools/wavebox/build.sh` makes the older 32-bit engine, `wavebox-x32`, which runs the factory modules as they are.

Documentation (in Portuguese, except the editor protocol's) is in [docs/wavebox](docs/wavebox): the
[guide](docs/wavebox/guia.md), [running it on Linux](docs/wavebox/linux.md), [VFX effects](docs/wavebox/vfx.md), the
[editor protocol](docs/wavebox/editor.md) and the [panel](docs/wavebox/panel-0xf.md).

The effect modules and the cabinet library come from the manufacturer's firmware: for your own use, not to be
redistributed.

## waveod-desktop

    cd ../wavebox-desktop
    cmake --preset desktop && cmake --build --preset desktop          # needs libasound2-dev libgtk-3-dev
    (cd ../waveod/studio/ui && npm ci && DESKTOP_WEB_DIR=../../../wavebox-desktop/build/desktop/web npm run build:desktop)
    build/desktop/waveod-desktop

The files and the sound devices are chosen in the program's window. See [docs/desktop.md](../wavebox-desktop/docs/desktop.md).

## The web editor

[studio/web](../waveod/studio/web) is the editor's protocol client, with no Python behind it; `studio/ui` is the interface. See
[studio/web/README.md](../waveod/studio/web/README.md).

## Licence and credits

MIT ([LICENSE](../waveod/LICENSE)); parts that come from others keep their own terms ([THIRD_PARTY.md](../waveod/THIRD_PARTY.md)).
Based on **waveOD** by Marcos Medeiros. Not affiliated with or endorsed by Valeton or Sonicake.
