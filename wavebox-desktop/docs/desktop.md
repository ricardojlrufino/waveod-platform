# waveod-desktop: waveOD as a PC program

waveOD running on a PC: the same **rig** as the pedal (presets, series / parallel / dual, lanes, scenes, controls,
modulators), edited by a page over a WebSocket with waveOD's editor protocol. x86-64 Linux, and Windows (being tried). How it relates to
the other targets: [targets.md](../../waveod/docs/targets.md).

## Two sample rates

The engine runs at one rate, decided by the store when it is created (`--rate`), and each rate has its own effects. An
effect of the other rate is not in the menus, and a preset that names it shows it as missing and passes the signal.

| | 48000 Hz (new stores) | 44100 Hz (`--rate 44100`) |
|---|---|---|
| Effects | the GP-150's `.vfx` (`--vfx`) | the Matribox's C ports and waveOD's own blocks |
| Cabinets | the GP-150's (`CAB/` in the effects' folder), 2048 samples | the Matribox's (`--factory`), 1024 samples |
| User IRs | 2048 samples | 1024 samples |
| Presets brought in | GP-150 `.prst` (`--import`) | the Matribox's factory presets (`--factory`) |
| Both | NAM, user IRs, Volume, FX loop blocks | |

A store keeps its rate: another rate takes another store. A store made before this choice is a 44100 Hz one. At
48 kHz the converters' input / output filters of the pedal are left out, and a 48 kHz NAM capture runs without resampling.

    cmake --preset desktop && cmake --build --preset desktop          # needs libasound2-dev
    (cd ../wavebox-web && npm ci && WEB_OUT_DIR=../wavebox-desktop/build/desktop/web WEB_ASSETS_DIR=../wavebox-desktop/assets npm run build:desktop)
    build/desktop/waveod-desktop                                        # everything else is chosen in its window

The commands run from `wavebox-desktop/`. The sources named below are in `waveod/` (`WAVEOD_DIR` if it is elsewhere),
except `src/platform/desktop/`.

No option is needed: the sound devices and the files are chosen in the editor's **Settings** screen. The options
below set the same things from a terminal and win over what was kept.

## Files

What the **Settings** screen chooses is kept in `~/.config/waveod-desktop/storage` (the sound devices in `audio`, beside it):

- **Store** (`--store`; `~/.local/share/waveod-desktop/waveod.bin` if none was chosen): presets, settings and the user IR
  and NAM slots the editor writes. Open one, or make a new one at 48 or 44.1 kHz. The program then starts again by itself.
- **Import GP-150 presets** (48 kHz) and **Import Matribox factory** (44.1 kHz): as `--import` and `--factory` below.
- **Marketplace** (**Browse marketplace** on the VFX page): the store itself opens in a tab, as
  `#/?app=<port>&k=<key>&target=vfx-x86_64`. There the person signs in and buys as always; **Install** downloads in the page
  (the marketplace's rules decide, as for a pedal by MIDI) and POSTs the file to `t3k/market_helper.py` on 127.0.0.1, which
  takes it only from the store's origin and with that key. It is written into `imported/`, sealed to this computer: a copy
  of the file does not load elsewhere. This is an obstacle and not a lock: the program is open source. The program never
  holds the account. The browser may ask to let the site reach this computer.
  To try the store's pages without publishing them, put their address in `~/.config/waveod-desktop/market_site`
  (`http://localhost:5174/marketplace.html`, with `npm run dev:marketplace` running in fx-studio's `frontend/`) and remove
  the file afterwards.
- **Cards**: the VFX page shows each imported effect with its cover, author, description and knobs, read by the page from the
  marketplace's public listings (kept for offline use). Of an effect that is not there, the description and the knobs are the
  file's own (the `vfx` command of `host.c`). The buttons at the top show one block type. **Use** puts the effect over the
  chain's block of the same type (the selected one, or else the first), or into a new block when there is none.
- **Imported effects**: the web editor's **VFX** page sends a `.vfx` to the program, which checks it and writes it into
  `imported/`, named by its block id (the same effect again takes its place). A `.vfx` in `imported/` inside the effects' folder is loaded after the others and marked
  "imported" in the editor. One with the id of an effect already there is left out.
- **Three folders**, watched: effects (`.vfx`, `--vfx`), IRs (`.wav`, `--irs`) and NAM (`.nam`, `--nam`). By default they
  are `vfx/`, `irs/` and `nam/` beside the program, each one if it is there, or else in `~/.local/share/waveod-desktop/`
  (made at the first start). The cabinets are the `CAB/`
  folder inside the effects' one, and have no setting of their own. Folders inside them are read too, three deep. A file put in, changed or taken out is
  noticed within a few seconds, and the chain is built again (a short silence).

The cabinets and the files of the IR and NAM folders are not copied into the store and are not limited to its slots (512 of each):
they follow the pedal's own items in the Cab, User IR and Clone menus, named after the file. A preset refers to one by its
path inside the folder, so renaming or moving a file there loses the reference. When the file is missing the block shows as
missing and passes the signal, and it comes back with the file. A WAV is taken from its first channel, resampled to the
engine's rate if needed, and cut at 2048 samples (1024 at 44.1 kHz). A cabinet folder may carry a `.tsv` (`number, id,
name, category, file`, tab-separated) that gives its files their names and ids: with the GP-150's, imported presets find
their cabinets. Mic B of a Cab or IR block is kept by its position in the list, so it may point elsewhere after files are
added or removed.

## First run

When the store to be opened is not there (and none was given by `--store`), the window asks:

1. **Which pedal**: Matribox II Pro (44.1 kHz) or GP-150 / 180 (48 kHz). Each has a store of its own in the program's data
   (`matribox.bin`, `gp150.bin`), made from `factory/` beside the program; one that is already there is kept.
2. **The GP-150's effects**, if the effects' folder has no `.vfx`: `t3k/effects_helper.py` (Python 3) downloads the package
   named in `t3k/repo.json`, or takes a `.zip` from this computer, and takes only the one with that SHA-256.
3. **Sound setup**: the Settings screen without the files.

**Change pedal**, on that screen, asks the first question again, and **Factory Reset** puts the factory store of the
pedal over the one in use (the old one stays beside it, `.before-reset`). The step still to be done is kept in the configuration
(`setup`). The build copies `factory/*.bin` beside the program. The pictures of the pedals are in
`assets/pedals/`: the web build for the program takes them into its `web/` folder when `WEB_ASSETS_DIR` names `assets/`.

## Factory stores

`tools/factory_stores.py` makes the stores in `factory/`, one per pedal:

- `gp150.bin` (48 kHz): the 100 factory presets of the GP-150's update file (its section `f`), written as `.prst` and
  brought in with `--import`. The one preset that uses a user IR has that block off. Footswitch controls are not carried
  over. It names the effects and cabinets by id, so it takes them in the effects' folder to sound.
- `matribox.bin` (44.1 kHz): the Matribox II Pro's factory presets and cabinets, as `--factory`.

They hold the makers' content. Both are in git, so a build has them; run the script again to make them anew.

    python3 -I tools/factory_stores.py gp150 "GP-150 Firmware V1.1.1.bin" --htfw <fx-studio>/devices/fx-valeton-gp150 --vfx <effects>
    python3 -I tools/factory_stores.py matribox ../waveod/blobs/QME-200_FW_USB_V1.2.2.bin

## Options

- `--factory FILE` (44100 Hz) copies the 120 factory presets and the factory cabinets out of the original pedal's firmware file (an
  `FRMW` container, the user's own copy) into the store. Once is enough. The presets show in every place without a preset
  of its own. The original's effect modules are ARM code and do not run here; the blocks ported from them to C
  (`src/blocks/*/`, [stock_port.md](../../waveod/docs/stock_port.md)) play in their place. `tools/gen_stock_ids.py` (of `wavebox-desktop/`) writes the table that
  says which block is which effect (`src/platform/desktop/stock_blocks.h`); run it after adding a port.
- `--store` is an 8 MB file laid out like the pedal's flash, created at the first start. Without `--factory` there are no
  factory presets: all 240 start empty.
- `--vfx DIR` (48000 Hz) loads the `.vfx` files of the folder (their `vfx-x86_64` builds, up to 600). Each shows up in its
  block's menu, in the order of the file names. A preset that uses a VFX which is not in the folder shows it as missing,
  and the block passes the signal.
- `--irs DIR`, `--nam DIR`: the folders above. The cabinets
  of the GP-150 play at the level of its CAB (within 0.1%, measured against the original module in emulation).
- `--import FILE.prst` (48000 Hz, may be repeated) converts a GP-150 preset into the store: the chain in its order, each
  block with the effect of the same GP-150 id, CAB as a cabinet or a user IR. The number at the start of the file's name is
  the preset it overwrites; without one, the next after the last imported. Left out, and said at start: SnapTone (the NS
  block), an effect with no `.vfx`, and a user IR whose slot is empty (the block is imported off).
- **NAM and IRs** also come from the editor, as on the pedal (20 slots of each, kept in the store). NAM runs as **A2-Lite** (the capture made by
  `studio/waveod_studio/nam.py`); A2 Full does not run here yet. An IR is 1024 samples at 44.1 kHz, or 2048 at 48 kHz.
- `--audio miniaudio` opens the devices through miniaudio (`third_party/miniaudio`), for the systems without ALSA. It is
  not the default on Linux. `--latency-test` plays a burst of noise and finds it in the input, which must hear the output.
  Through PipeWire (an output and its own monitor, 48 kHz, `--periods 3`): ALSA 6.67 ms, miniaudio 16.00 ms. On a GP-150
  opened directly (`--card GP150 --in 5 --out 1`, the pedal's own mix; two runs of each):

  | `--periods` | ALSA | miniaudio |
  |---|---|---|
  | 2 | 10.29, 11.25 ms | drops out (75 late blocks) |
  | 3 | 11.33, 9.88 ms | drops out (75 late blocks) |
  | 4 | 10.58, 11.08 ms | 15.90, 16.10 ms |

  So ALSA stays on Linux. Its delay changes by about 1 ms from one start to the next, and does not follow `--periods` here.
- `--card` is the ALSA name (`cat /proc/asound/cards`), opened directly as `hw:`, `pcm:DEVICE` (`pcm:default` goes
  through the system's sound server) or `pulse:NAME` (a sound server's sink or source, `pactl list short sinks` /
  `sources`). It sets the input and the output; `--out-card` chooses another output. Without it there is no sound.
  `--in N` is the channel the guitar is on, `--out N` the first of the two output channels.
- The window lists the input and the output devices apart. **Direct** has the least delay, takes the card for itself and
  offers every channel it has. **Shared, sound server** goes through PipeWire / PulseAudio with the other programs, with
  more delay, a conversion to the server's rate and two channels only. Two different cards run on two clocks: expect a
  late block now and then.
- Audio runs at the store's rate in blocks of 64 frames. For real-time priority the user needs `rtprio` in
  `/etc/security/limits.conf`; without it the program says so and the audio may drop out under load.
- Least CPU: x86-64-v3 (AVX2). For another one, `-DWAVEOD_DESKTOP_ARCH=x86-64-v2`.

## Windows

`WaveBOX.exe` is built on Linux by MinGW-w64 (`apt install mingw-w64`), one file without DLLs; the page goes in `web/` beside
it, and the helpers of TONE3000 and of the marketplace in `t3k/`, which need Python 3 (`python/python.exe` beside the program,
or the one that is installed).

```
cmake --preset windows -DASIO_SDK=/path/to/asio && cmake --build --preset windows
```

- **ASIO** is the way to play: an input and an output of one driver, on one clock. `--card "asio:NAME"`, or **NAME (ASIO)** in
  Settings, where choosing it on one side takes the other along. The buffer asked for is the size the driver takes that is
  nearest to (`periods` - 1) x 64 samples, and the driver holds two. **Driver settings** opens the driver's own window.
- Without it there are Windows' own devices (WASAPI, shared, through miniaudio), with more delay.
- Everything is in `%LOCALAPPDATA%\waveod-desktop`: the settings, the store and the folders. The store is the
  same file as on Linux. An effect installed from the marketplace is sealed to the computer: it is installed again on another.
- **The ASIO SDK is not in this repository.** `ASIO_SDK` is the folder of https://github.com/audiosdk/asio; without it the program
  is built with WASAPI only. The SDK has two licences: under the GPL 3 the program that is given to others has to be under
  it too; under Steinberg's own, an agreement has to be signed before publishing. Neither was chosen yet: a build with ASIO is
  not to be distributed until then.
- Tried on Windows 11 in VirtualBox with the GP-150 and Valeton's ASIO driver, where it plays; the delay was not measured there.
  Under wine, with a pretend ASIO driver that plays into its own input, the round trip was the expected one with buffers of 64
  to 512 samples. The helpers were not tried on Windows.
- Started from its icon it writes what it does to `%LOCALAPPDATA%\waveod-desktop\log.txt`: the lines `asio:` say what a driver
  answered.

## The window

The program's window is the web editor, opened when the program starts, without tabs or address bar.
[WebUI](https://github.com/webui-dev/webui) (`third_party/webui`) does it with the browser that is installed, one already
running first: Chrome, Edge, Brave and the like; Firefox opens a plain window. The browser's usual profile is used, so its
sign-ins are there. If none opens, the terminal says so, with the address to open.

Closing the window ends the program: it waits 8 seconds without a page, so that loading the page again does not. Another
tab with the editor open keeps it running; **Quit WaveBOX** ends it at once. Started a second time, the program opens the
editor of the one that runs. Without a display, or with `--no-window`, nothing is opened and it runs until it is stopped.
`--editor-url` opens another page in the place of the program's own.

The editor's **Settings** screen has:

- **Audio**: the input device and channel, the output device and channels (a stereo pair, or one channel with both sides
  mixed), the buffer, input and output gain, the two levels, the load and the late blocks. Cards plugged in or out show in
  the lists by themselves. When a device in use is pulled out the screen says so, and it plays again when the device is
  back. **Stop** closes the sound devices, leaving them free for other programs, while the editor keeps working; **Start**
  opens them again (also the way to retry a device that was busy). A change applies at once, without restarting, and is kept
  in `~/.config/waveod-desktop/audio`; options given on the command line win over it.
- **Files**: the store, the imports and the folders of the section above. The program lists this computer's folders for the
  page to choose from, as a browser does not tell paths.

## The web editor

[wavebox-web](../../wavebox-web): the interface of waveOD Studio (`studio/ui`) over a client of its own. The program serves
the folder `web/` beside it (or `--web DIR`) on `http://127.0.0.1:8766` (`--web-port`), to this computer only, and prints
the address. It has:

- **the chain**: blocks, parameters, routing, lanes, scenes, preset volume and BPM, save;
- **presets**: load, rename, move, copy, duplicate, delete and undo, export and import of `.wvp`;
- **NAM** (`.nam` with an A2-Lite network) and **IRs** (`.wav`): picked and converted in the browser
  (`wavebox-web/src/proto/media.ts`).

**TONE3000** (the rail's item, or **Browse TONE3000** on the NAM and IRs pages): the flow of [tone3000.md](../../waveod/docs/tone3000.md),
run by the program with `python3` (`t3k/` beside it: that document's `tone3000.py` and a helper). The sign-in opens in a
window of the browser, and the model chosen is saved into the NAM or IRs folder, not into a slot.

Not there yet: the controls editor, global settings, favorites and the block clipboard, preset comparison, backup and
restore, packs (`.wvpack`). The server takes one page
at a time: a second tab takes it over.

A page that is not served by this computer also needs `--ws-origin`.

## How it is put together

The program compiles the application's sources (`cmake/sources.cmake`) without the screens, `app/app.c` and the USB
stack, over a platform layer of its own in `src/platform/desktop/`:

| File | What |
|---|---|
| `main.c` | start-up and main loop (in the place of `app/app.c`) |
| `flash.c` | the flash in a file, with a minimal effect library and an IR directory, both generated there |
| `storage.c` | the files chosen: kept, watched, read again |
| `media.c` | the folders' cabinets, IRs and NAM captures, in memory |
| `audio.c` | the engine's blocks in the place of the DMA interrupt, over the devices of `audio_dev.h` |
| `audio_alsa.c` | ALSA (Linux) |
| `windows/audio_asio.cpp` | ASIO (Windows) |
| `os_linux.c`, `os_windows.c` | what each system does its own way (`os.h`); `child_windows.c` and `windows/` are the rest of Windows' |
| `audio_mini.c` | miniaudio: Windows' own devices (WASAPI), and `--audio miniaudio` on Linux |
| `latency_test.c` | `--latency-test`: the round trip of the chosen devices |
| `host.c` | the Settings screen's commands |
| `audio_settings.c` | the cards there are and the settings file |
| `watch.c` | cards plugged in and out |
| `web.c` | the web editor's files over HTTP |
| `browser.c` | the program's window: the web editor, by WebUI |
| `midi_port.c` | the virtual MIDI port (Linux) |
| `midi_control.c` | the control changes, as the pedal takes them |
| `gp150_prst.c` | a GP-150 `.prst` into the store |
| `vfx.c` | each `.vfx` as a block (`sdk/wvfx.h`), loaded by `platform/linux/a64load.c` |
| `hw.c` | clock, MIDI/USB (the WebSocket) and what a PC does not have |

The blocks the pedal takes as modules (drives, modulations, delay, reverbs, synths) are built in here
(`engine/blocks.c`), because a PC cannot run their ARM code.

The application assumes that the audio interrupt never runs beside the main loop. On the PC both threads are kept on one
CPU, the audio's at real-time priority; without that priority they run freely, and a preset change may fail.

## The GP-150's MIDI port

On Linux the program makes a virtual MIDI port, `GP-150` / `GP-150 MIDI 1` (ALSA sequencer; `--no-midi` leaves it out),
for the programs that control that pedal through ALSA's sequencer: controllers, DAWs, scripts, a browser's Web MIDI:

- **program change** loads a preset;
- **control changes**, as the GP-150 takes them: the preset's own MIDI links, else blocks on / off (43-54, by chain
  position), preset down / up (24 / 25), scene (30, values 0-3), tempo (68 and 69: 40 + CC 69 + 128 x CC 68) and tap (70).
  Left out: the footswitch mode (31), the tuner (58) and the pedal's global links;
- **SysEx**: waveOD's editor protocol (group `0xF`). The maker's own protocol, which its software speaks, is not there.

Nothing else goes out: as the pedal, it sends no thru. The web editor and the port work at once, and each receives what
the program sends to the other. With a real GP-150 plugged in there are two ports of that name, and a program that looks
for it by name may take either. It is a sequencer port and not a USB device: a program does not see it if it opens the raw
MIDI device (as waveOD Studio does on Linux), looks for the pedal by its USB ids, or runs in a virtual machine. Windows
has no port: a program cannot create one there.

## WebSocket

On `127.0.0.1:8765` (`--ws [ADDR:]PORT`). A `.vfx` is native code that the program runs, so without `--ws-origin` only
pages served by the computer itself (`localhost`, `127.0.0.1`, `[::1]`) and programs that send no `Origin` are let in. A
page published elsewhere needs `--ws-origin https://...`. There is no password, and who connects can list this
computer's folders and choose the program's files: do not open it to the network without need.
