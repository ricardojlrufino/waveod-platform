# waveod-desktop: waveOD as a PC program

waveOD running on a PC, without the factory effects: the same **rig** as the pedal (presets, series / parallel / dual,
lanes, scenes, controls, modulators), **waveOD's own blocks**, **NAM**, **user IRs** and **VFX**, edited by a page over a
WebSocket with waveOD's editor protocol. x86-64 Linux only for now. How it relates to the other targets:
[targets.md](targets.md).

    cmake --preset desktop && cmake --build --preset desktop          # needs libasound2-dev libgtk-3-dev
    build/desktop/waveod-desktop --store presets.bin [--vfx DIR] [--card NAME]

- `--store` is an 8 MB file laid out like the pedal's flash, created at the first start. It holds presets, settings, IRs
  and NAM captures. There are no factory presets: all 240 start empty.
- `--vfx DIR` loads the `.vfx` files of the folder (their `vfx-x86_64` builds, up to 64) at start. Each shows up in its
  block's menu, after waveOD's blocks. A preset that uses a VFX which is not in the folder shows it as missing, and the
  block passes the signal.
- **NAM and IRs** are sent by the editor, as on the pedal (20 slots of each). NAM runs as **A2-Lite** (the capture made by
  `studio/waveod_studio/nam.py`); A2 Full does not run here yet. An IR is 1024 samples at 44.1 kHz.
- `--card` is the ALSA name (`cat /proc/asound/cards`), opened directly as `hw:`, or `pcm:DEVICE` (`pcm:default` goes
  through the system's sound server). Without it there is no sound. `--in 2` takes the guitar from the second channel.
  `pulse:OUTPUT,INPUT` opens a sound server's sink and source by name (`pactl list short sinks` / `sources`). The window
  lists both ways for each card: **direct** has the least delay and takes the card for itself; **shared, sound server**
  goes through PipeWire / PulseAudio with the other programs, with more delay and a conversion to the server's rate. With
  more than two channels the server mixes them down to two, where direct takes the first two.
- Audio runs at 44.1 kHz in blocks of 64 frames. For real-time priority the user needs `rtprio` in
  `/etc/security/limits.conf`; without it the program says so and the audio may drop out under load.
- Least CPU: x86-64-v3 (AVX2). For another one, `-DWAVEOD_DESKTOP_ARCH=x86-64-v2`.

## The window

The program opens a small window of the system's (GTK 3): the sound card, the guitar input, the buffer, input and output
gain, the two levels, the load and the late blocks. A change applies at once, without restarting, and is kept in
`<store>.audio`; options given on the command line win over it. Closing the window ends the program. Without a display,
or with `--no-window`, it runs without one.

**Open editor** opens the web editor in the browser, at the address typed in the window (or `--editor-url`). The web
editor (`studio-web`) has no page yet. A page that is not served by this computer also needs `--ws-origin`.

## How it is put together

The program compiles the application's sources (`cmake/sources.cmake`) without the screens, `app/app.c` and the USB
stack, over a platform layer of its own in `src/platform/desktop/`:

| File | What |
|---|---|
| `main.c` | start-up and main loop (in the place of `app/app.c`) |
| `flash.c` | the flash in a file, with a minimal effect library and an IR directory without cabinets, both generated there |
| `audio.c` | ALSA; a thread in the place of the DMA interrupt |
| `window.c`, `audio_settings.c` | the window; the cards there are and the settings file |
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
