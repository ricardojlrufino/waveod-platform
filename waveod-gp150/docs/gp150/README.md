# waveOD on the Valeton GP-150 (proof of concept, in development)

Own firmware for the GP-150, built on waveOD. This folder holds the GP-150 documentation; the other files in `docs/`
describe the Matribox II Pro (QME-200) and do not apply to this pedal unless a GP-150 document says so.

| Where | What |
|---|---|
| `src/board/gp150`, `src/ui/gp150` | the firmware (build target `gp150-min`, PC simulator `gp150-sim`) |
| `tools/gp150` | packer, flasher, emulator (checks and interactive window), converters, study tools |
| `.local/gp150` (not in git) | the manufacturer's firmware, the reference capture, presets, traces, screenshots |

Documents:

- [port_notes.md](port_notes.md): the board, boot, update format, buttons and what was proven on the pedal.
- [partial_update.md](partial_update.md): flashing only what changed (seconds instead of minutes), and when not to.
- [roadmap.md](roadmap.md): pending work, order of work and the stages of the interface.
- [ui_navigation.md](ui_navigation.md): interface rules.
- [bluetooth.md](bluetooth.md): the Bluetooth module: SPI link, protocol, what the own firmware does.
- [suite_protocol.md](suite_protocol.md): the original editor's protocol over USB and BLE.
- [vfx.md](vfx.md): effects installed by the user (VFX).
- [usb_loop.md](usb_loop.md): USB audio and the USB loop (the computer as an effects loop): send, return, channels, status.
- [original_screens.md](original_screens.md): screens of the original firmware (the images are generated locally).

## Setting up the tools

Needs Python 3.12 and `liblzo2` (Debian/Ubuntu: `apt install liblzo2-2`). Commands run from the repository root.

```sh
python3 -m venv .local/venv && .local/venv/bin/pip install -r tools/gp150/requirements.txt
```

Files to put in `.local/gp150/` (`tools/gp150/paths.py` lists them and the environment variables that override them):

| File | What |
|---|---|
| `firmware/GP-150 Firmware V1.1.1.bin` | the manufacturer's update, V1.1.1 |
| `firmware/GP-150_V1.1.1_base.bin` | the image `pack_waveod.py` builds on and the one to go back to |
| `firmware/firmware-update.pcapng`, `firmware-update-image.bin` | a USB capture of a real update and the image sent in it; `flash_pedal.py` writes nothing unless it reproduces this capture |
| `presets/*.prst` | presets of the original, used by some checks |
| `gp150.webp` | photo of the pedal for `web_waveod.py` (1200 x 812, front view) |

`presets.py show` only reads; `presets.py send` **overwrites** the destination preset on the pedal (`001-...prst` goes to
preset 01, or use `--at 5`).

## Building and testing

From `waveod-gp150/`, with waveOD's tree beside it (`WAVEOD_DIR` elsewhere):

```sh
P=.local/venv/bin/python; L=.local/gp150
export ATFE_ROOT=<arm toolchain, ATfE 23.1>
cmake --build --preset fw --target gp150-min
$P tools/gp150/pack_waveod.py $L/firmware/GP-150_V1.1.1_base.bin build/fw/gp150-min.elf $L/images/waveod.bin
$P tools/gp150/emu_waveod.py $L/images/waveod.bin build/fw/gp150-min.elf $L/work/trace.pkl $L/work/trace2.pkl screen.png
$P -u tools/gp150/flash_pedal.py flash $L/images/waveod.bin --yes --enter     # ~7 min, in the background

# GP-150 screens on the PC (script commands at the top of src/ui/gp150/sim_main.c)
WAVEOD_HOST_CC=clang-18 cmake --preset host && cmake --build --preset host --target gp150-sim
./build/host/gp150-sim FOLDER < script
$P tools/gp150/live_waveod.py $L/images/waveod.bin build/fw/gp150-min.elf    # the real firmware in a window
$P tools/gp150/web_waveod.py $L/images/waveod.bin build/fw/gp150-min.elf     # the same on a photo of the pedal
```

### The web editor on the emulator

With nothing flashed: `--editor` makes `web_waveod.py` bridge the page's messages to
the emulated USB MIDI port (`emu_bridge.py`; a WebSocket on `127.0.0.1`, one SysEx per message, one page at a time).

```sh
$P tools/gp150/web_waveod.py $L/images/waveod.bin build/fw/gp150-min.elf --editor 8790   # leave it running
cd ../wavebox-web && npm run dev                                                        # another terminal
```

Then open <http://localhost:5173/?demo=ws://127.0.0.1:8790> (any free port, the same in both). Page and emulator work
together; what is saved lasts until the emulator restarts. A change in the firmware needs a new build and image, then a
restart of the emulator. No sound, and times and DSP load mean nothing; Web MIDI and the USB wire are only checked on the
pedal. Without a window, `emu_editor.py IMAGE ELF` checks the editor's protocol.
