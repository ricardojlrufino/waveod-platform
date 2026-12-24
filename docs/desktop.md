# waveod-desktop: waveOD as a PC program

waveOD running on a PC, without the original firmware (its effects play as their C ports): the same **rig** as the pedal (presets, series / parallel / dual,
lanes, scenes, controls, modulators), **waveOD's own blocks**, **NAM**, **user IRs** and **VFX**, edited by a page over a
WebSocket with waveOD's editor protocol. x86-64 Linux only for now. How it relates to the other targets:
[targets.md](targets.md).

    cmake --preset desktop && cmake --build --preset desktop          # needs libasound2-dev libgtk-3-dev
    (cd studio/ui && npm ci && npm run build:desktop)                  # the web editor, into build/desktop/web
    build/desktop/waveod-desktop --store presets.bin [--vfx DIR] [--card NAME]

- `--factory FILE` copies the 120 factory presets and the factory cabinets out of the original pedal's firmware file (an
  `FRMW` container, the user's own copy) into the store. Once is enough. The presets show in every place without a preset
  of its own. The original's effect modules are ARM code and do not run here; the blocks ported from them to C
  (`src/blocks/*/`, [stock_port.md](stock_port.md)) play in their place. `tools/gen_stock_ids.py` writes the table that
  says which block is which effect (`src/platform/desktop/stock_blocks.h`); run it after adding a port.
- `--store` is an 8 MB file laid out like the pedal's flash, created at the first start. It holds presets, settings, IRs
  and NAM captures. Without `--factory` there are no factory presets: all 240 start empty.
- `--vfx DIR` loads the `.vfx` files of the folder (their `vfx-x86_64` builds, up to 64) at start. Each shows up in its
  block's menu, after waveOD's blocks. A preset that uses a VFX which is not in the folder shows it as missing, and the
  block passes the signal.
- **NAM and IRs** are sent by the editor, as on the pedal (20 slots of each). NAM runs as **A2-Lite** (the capture made by
  `studio/waveod_studio/nam.py`); A2 Full does not run here yet. An IR is 1024 samples at 44.1 kHz.
- `--card` is the ALSA name (`cat /proc/asound/cards`), opened directly as `hw:`, `pcm:DEVICE` (`pcm:default` goes
  through the system's sound server) or `pulse:NAME` (a sound server's sink or source, `pactl list short sinks` /
  `sources`). It sets the input and the output; `--out-card` chooses another output. Without it there is no sound.
  `--in N` is the channel the guitar is on, `--out N` the first of the two output channels.
- The window lists the input and the output devices apart. **Direct** has the least delay, takes the card for itself and
  offers every channel it has. **Shared, sound server** goes through PipeWire / PulseAudio with the other programs, with
  more delay, a conversion to the server's rate and two channels only. Two different cards run on two clocks: expect a
  late block now and then.
- Audio runs at 44.1 kHz in blocks of 64 frames. For real-time priority the user needs `rtprio` in
  `/etc/security/limits.conf`; without it the program says so and the audio may drop out under load.
- Least CPU: x86-64-v3 (AVX2). For another one, `-DWAVEOD_DESKTOP_ARCH=x86-64-v2`.

## The window

The program opens a small window of the system's (GTK 3): the input device and channel, the output device and channels (a stereo pair, or one channel
with both sides mixed), the buffer, input and output
gain, the two levels, the load and the late blocks. Cards plugged in or out show in the lists by themselves. When a device in use is pulled out the window says so, and
it plays again when the device is back. **Stop** closes the sound devices, leaving them free for other programs, while the editor keeps working; **Start** opens
them again (also the way to retry a device that was busy). A change applies at once, without restarting, and is kept in
`<store>.audio`; options given on the command line win over it. Closing the window ends the program. Without a display,
or with `--no-window`, it runs without one.

**Open editor** opens the web editor in the browser: the one the program serves, or the address typed in the window (or
`--editor-url`).

## The web editor

The interface of waveOD Studio (`studio/ui`) over `studio-web`'s client (`studio/ui/src/lib/ws.ts`). The program serves
the folder `web/` beside it (or `--web DIR`) on `http://127.0.0.1:8766` (`--web-port`), to this computer only, and prints
the address. It has:

- **the chain**: blocks, parameters, routing, lanes, scenes, preset volume and BPM, save;
- **presets**: load, rename, move, copy, duplicate, delete and undo, export and import of `.wvp`;
- **NAM** (`.nam` with an A2-Lite network) and **IRs** (`.wav`): picked and converted in the browser
  (`studio-web/src/proto/media.ts`).

Not there yet: the controls editor, global settings, favorites and the block clipboard, preset comparison, backup and
restore, packs (`.wvpack`), installing VFX from the page (they are files in `--vfx`), TONE3000. The server takes one page
at a time: a second tab takes it over.

A page that is not served by this computer also needs `--ws-origin`.

## How it is put together

The program compiles the application's sources (`cmake/sources.cmake`) without the screens, `app/app.c` and the USB
stack, over a platform layer of its own in `src/platform/desktop/`:

| File | What |
|---|---|
| `main.c` | start-up and main loop (in the place of `app/app.c`) |
| `flash.c` | the flash in a file, with a minimal effect library and an IR directory without cabinets, both generated there |
| `audio.c` | ALSA; a thread in the place of the DMA interrupt |
| `window.c`, `audio_settings.c` | the window; the cards there are and the settings file |
| `watch.c` | cards plugged in and out |
| `web.c` | the web editor's files over HTTP |
| `vfx.c` | each `.vfx` as a block (`sdk/wvfx.h`), loaded by `platform/linux/a64load.c` |
| `hw.c` | clock, MIDI/USB (the WebSocket) and what a PC does not have |

The blocks the pedal takes as modules (drives, modulations, delay, reverbs, synths) are built in here
(`engine/blocks.c`), because a PC cannot run their ARM code.

The application assumes that the audio interrupt never runs beside the main loop. On the PC both threads are kept on one
CPU, the audio's at real-time priority; without that priority they run freely, and a preset change may fail.

## WebSocket

On `127.0.0.1:8765` (`--ws [ADDR:]PORT`). A `.vfx` is native code that the program runs, so without `--ws-origin` only
pages served by the computer itself (`localhost`, `127.0.0.1`, `[::1]`) and programs that send no `Origin` are let in. A
page published elsewhere needs `--ws-origin https://...`. There is no password: do not open it to the network without need.
