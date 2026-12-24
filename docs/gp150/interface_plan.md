# Plan of the own firmware's interface on the GP-150 (2026-12-07)

The **what** is in [ui_navigation.md](ui_navigation.md) (rules and screens approved by the owner). This document is the
**how**, in stages that fit one work session each. When a stage ends: record here what was proven and the lessons.

## Pending

The single list of what is missing (updated 2026-12-14, after stage 8). When an item is done, remove it from here and
record it in its stage.

**Implemented, still to be proven on the pedal by the owner**

- Tap tempo (`s20`): GLOBAL > TEMPO, Sync parameters, a footswitch with no block in stomp mode, BPM saved in the preset.
- Output R stereo / mono (`s18`).
- Screen off by timeout and RESET (`s17`).
- GLOBAL cards with icons (`s19`, `s20`).
- Free chain with repeated blocks (stage 8): sound, preset changes, adding and deleting; the DSP of two or three of the
  heavy blocks.

**To do**

| Item | What is missing | What to reuse |
|---|---|---|
| Global EQ (group 4 of GLOBAL) | waveOD's DSP, ranges and curve at 48 kHz; a new 320×240 screen | "Survey of waveOD", below |
| USB audio | **in the build, untested on the pedal**: 48 kHz, 6 in / 4 out or 8 in / 6 out, with the USB loop (send / return) | `src/usb/usb_audio.c`; [usb_loop.md](usb_loop.md) |
| USB Audio setting: Dry / Wet for USB L and R | the original firmware lets the owner set each of the left and right USB channels to Dry or Wet; waveOD has no such setting (asked by the owner, 2026-12-16). Screen in GLOBAL, kept with the settings; which of the recording and playback channels it moves is still to be read in the original | the USB audio and loop (`src/board/gp150/audio.c`, `docs/gp150/usb_loop.md`) |
| waveOD Studio MIDI protocol (control from the computer) | today only update and preset store (`midi_in.c`) | `src/editor/`, `studio/` |
| NAM and SnapTone captures | the NS block does not load (needs a capture); sending from the computer | `src/nam/` |
| IR upload | user IRs do not show in the CAB list; sending from the computer | `src/fw/ir_store.c`, `ir_fs.c` |
| Bluetooth and AUX volume | a setting for each input in GLOBAL | [bluetooth.md](bluetooth.md) |

## Order of work (redone 2026-12-17, to be confirmed by the owner)

The drum machine is out. OpenGP150 (GPL-3.0; waveod is MIT) is only a hardware reference: no code is copied from it.
This replaces the earlier exclusion of the EXP / FS jack; MIDI over BLE beyond what already receives stays out.

| # | Item | Contents | Starts from |
|---|---|---|---|
| 1 | USB audio | merge `feature/gp150-usb-loop` (audio and loop, never tried on the pedal); prove enumeration, update over MIDI, audio and load; then the Dry / Wet setting of USB L / R | `usb_loop.md` |
| 2 | MIDI control with tables | waveod's control table per preset and global (footswitches and CC): CC over USB, then the CONTROLS screens redrawn for 320×240 | `model/control.c`, `ui/midi_control.c`, `docs/controls.md` |
| 3 | EXP / FS jack | expression pedal, external footswitches, TRS MIDI IN, all as sources of the same table | `model/expression.c`; OpenGP150 for pins and mux |
| 4 | Battery and charging | read only first (power controller on LPUART5), settings later | OpenGP150 for the protocol, checked against the original |
| 5 | Global EQ | as in "Survey of waveOD" | `dsp/global_eq.c` |
| 6 | NAM / SnapTone and IR upload | captures in NS, user IRs in CAB, sent from the computer | `src/nam/`, `fw/ir_store.c` |
| 7 | Looper | | `engine/looper.c` |

**Done (2026-12-17)**

- **1. USB audio:** branch merged; emulator checks pass; on the pedal the card enumerates (6 out / 8 in, 48 kHz),
  records, and the next update over MIDI is the proof left for the update path. **To check by ear:** recording, playback,
  the loop and the DSP load. Dry / Wet: GLOBAL > USB AUDIO sets recording 1 and 2, wet as made, from the original's REC Mode(L) / (R) screens; that
  those are recording channels 1 / 2 is inferred from the screens, not read in its code.
- **2. MIDI control:** menu > MIDI (`ui/gp150/gp_midi.c`): links per preset (saved with it) and global (record 3 of the
  store's map), block on / off (also inverted), parameter with its two ends, function, scene, nothing; learn; program
  change loads a preset; CC over USB and BLE. Emulator and simulator only; **to check on the pedal** with a controller.
  The footswitches stay on the CONTROLS screen; long press and momentary links are not offered.

- **3. EXP / FS jack:** GLOBAL > FOOTSWITCHES, E2: FS1 / FS2 (default), EXP, MIDI IN. EXP, FS1 and FS2 are sources of
  the same link table (LEARN takes them); a footswitch with no link steps the preset; the pedal's ends are learnt as it
  moves (one sweep calibrates). ADC1 channel 8, GPIO2.22, LPUART1: from OpenGP150 and the pin tables, **emulator only**.
  To check on the pedal: each mode, the pedal's direction, the TRS type (A / B) of MIDI IN.

- **4. Battery, read only:** ADC1 channel 14 (divider about 1.96) and GPIO1.11 (charger status); percentage in the top
  bar and GLOBAL > ABOUT. The power controller on LPUART5 is not spoken to, so there are no USB charge settings yet. To
  check: the voltage against a meter, the charge curve, GPIO1.11 unplugged.

- **5. Global EQ:** GLOBAL > EQ (`ui/gp150/gp_eq.c`, waveod's `dsp/global_eq.c` at 48 kHz), after the chain and not on
  Bluetooth / AUX / USB playback. Emulator only; to check on the pedal: the sound and the DSP load with all eight bands.

- **6. NAM captures and user IRs:** [user_slots.md](user_slots.md) (`tools/gp150/slots.py`; NAM in the NS block, IRs in
  CAB). SnapTone captures are not read. Emulator only for the sound.

- **7. Looper:** GLOBAL > LOOPER (`ui/gp150/gp_looper.c`, waveod's `engine/looper.c` at 48 kHz): A records / plays /
  overdubs, B stops / plays, B held erases; buffer in the SDRAM at `0x82000000` (about 164 s mono), undo, half speed,
  reverse, auto record, PRE / POST. No drum sync (no drums), levels not kept. To check on the pedal: the sound.

- **Battery indicator:** a panel on the home bar (cell filled to the level, "NN%", "+" and green while charging; colours and
  rules as OpenGP150: `ui/gp150/gp_battery.h`). The edit bar keeps the text. Its power controller's flags are not
  read, so a plug is the charger pin; no blinking animation (OpenGP150 has none, only the "+" and the colours).

**waveOD base: v0.5.0** (since `s21`, 2026-12-13; before v0.2.1; the owner saw `s21` work on the pedal). Branch
`feature/device-gp150-v050` (merge `ec7dba1`); the old branch `feature/device-gp150` (v0.2.1, `37b6c7f`) stays in
history only. What the port changed:

- Start-up, clock, time base and watchdog are v0.2.1 copies in `src/board/gp150/rt1062/` (v0.5.0's bring the overclock
  and crash records at Matribox addresses). **Pending:** survey what can be brought over.
- v0.5.0 leaves LVGL's RGB565 drawing out: `config/gp150/lv_conf.h` turns it back on (without it the screen is black,
  and the earlier checks passed like that; the emulator now requires a drawn home screen).
- `ui/theme.h` colours became theme roles: `gp_ui.c` defines the GP-150 palette.
- Tuner: `tuner_start` without the six-string view; `dsp/polytune.c`, `dsp/rfft.c` and `board/qme200/libm.c` are linked.
- Unit tests on Linux: `-lm` in `CMakeLists.txt` (132,088 checks, 0 failures).

**New screens** (owner, 2026-12-13): the ones ported are redrawn for the GP-150 (320×240, 2 footswitches, no touch),
**preferably keeping the same button usability as the original GP-150 firmware**
([original_screens.md](original_screens.md)). The existing screens stay as they are.

**waveOD features not ported yet** (listed 2026-12-13 from the [project page](https://zxmarcos.github.io/waveod/),
v0.5.0, made for the Matribox II Pro: 480×272 touch screen and 4 footswitches). No priority defined.

| Area | Feature |
|---|---|
| Chain | parallel and dual L/R; insert and swap blocks showing the result |
| Modulation | 4 modulators per preset (LFO, envelope, sequencer, ADSR) |
| Controls | single table of footswitches, expression pedals and MIDI (CC); MIDI clock out |
| Tools | looper; drum machine with rhythms from MIDI files; delay / reverb tail on preset change |
| Tuner | strobe; all six strings at once |
| Analysis | spectrum per block; latency meter |
| Own effects | 2 virtual mics on CAB / IR; pitch and polyphonic; circuit drives; SDK for user blocks |
| Presets | delete preset; auto cab; preset packs (Studio) |
| Studio | live editor, backup, NAM / IR / drum conversion, reamp, level matching |
| System | colour themes; CPU temperature protection; overclock |

**Future evolution: compatibility with the original firmware** (owner, 2026-12-13). The goal is what waveOD announces,
"nothing is lost on the way": read and write the original firmware's formats so that both read each other's presets; keep
presets, user IRs and captures; going back is one update; the part that installs updates is not touched. **Today on the
GP-150:** presets are in waveOD's format in their own area (`0xD00000`); the original does not read them and we do not
read its own (`presets.py` only converts `.prst` files from the computer). Going back is already one update and the
bootloader is not written. Still to survey where and how the original stores presets, IRs and captures.

**Hardware and checks**

- P10 outputs: tested by the owner and working; **only the stereo setting is left** (and mono).
- Function of GPIO1.22 and GPIO2.5.
- Which input pair is Bluetooth and which is AUX; bytes of service 4 ([bluetooth.md](bluetooth.md), "Still unknown").
- A preset name with more than 10 wide letters overflows the large title on the home screen.

**Undecided**

- Changing scene from a footswitch.
- A + B for 1 s still enters update mode (change once GLOBAL > UPDATE is proven).

**Out by the owner's decision:** input level, MIC/PHONES and EXP calibrate / EXP-FS (need a survey of the original);
MIDI over BLE.

**Before releasing to others:** remove `peek` / `poke` (`midi_in.c`, `peek.py`) and `bt_log` / `bt_count`.

## Starting point

- Own firmware proven on the pedal: audio, screen, 4 factory effects (one at a time), VOL and encoders
  ([port_notes.md](port_notes.md), stages 2 to 5).

Commands, from the repository root (setup in [README.md](README.md)):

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
```

Visual references (not in git, `.local/gp150/work/waveod-telas/`): waveOD screens and `desenhos.py`, which draws the
approved mock-ups; its sizes, colours and fonts are the layout specification.

## Visual identity (approved)

- 320×240, waveOD's background and greys, **blue accent `#4C8DFF`** instead of amber.
- **E0 highlight: a thin white frame** (about 1.5 px, offset from the item). White mode icon.
- Barlow Semi Condensed with anti-aliasing; small labels (9–11 px) in spaced semibold, never bitmap.
- waveOD icons (`src/ui/images/icons.c`, A8): 20 px categories in the chain, menu, mode, save, back, power, arrows.
- Category colours as in waveOD. BT sign in the top bar.

## Memory and screen facts

| Item | Fact | Status |
|---|---|---|
| App code | ITCM: `gp150.ld` limits it to `0x3e000`; effect code windows from `0x3e200` | proven |
| Full waveOD | 1.3 MB of `text`: does not fit ITCM; on the QME-200 LVGL runs from SDRAM | measured |
| SDRAM image | section `b` is 5.2 MB; the bootloader copies two images | proven on the pedal |
| RAM | free OCRAM for `.bss`: 128 KB at `0x20258000`; SDRAM 64 MB, effect windows from `0x81600000` | proven |
| LVGL | the GP-150 has its own configuration (`config/gp150/lv_conf.h`, 16 bits) | — |
| Screen | ST7789 on LPSPI4 at 66 MHz, sent **by columns** (panel column = y, row = x): the flush transposes | proven |
| Full frame | 1.23 Mbit, about 19 ms of bus | eDMA (channels 10 and 26 belong to audio) |

## Stages

In all of them: what is visual is shown to the owner (simulator or emulator image). Flashing the GP-150 no longer waits
for approval (see "Cautions").

### 1. Graphics base: LVGL on the GP-150

1. Measure how much ITCM and SDRAM a minimal LVGL takes (16 bits). Decide LVGL or own drawing with an anti-aliased font.
2. Run code from SDRAM: extend `gp150.ld` and the packer, check MPU and cache (`system_memory_init`).
3. eDMA flush with the column transposition.
4. Fonts in the drawings' sizes (`tools/mkfonts.py`) and the icons used.
5. **PC simulator for the GP-150 screens** (script of controls, 320×240 PNG). The ARM emulator still checks the firmware,
   but it is slow and has defects with IT blocks: it must not be the only visual proof.

**State (2026-12-07): done.** Decision: **LVGL**. Measured in the firmware (16 bits): LVGL 134 KB, fonts ~125 KB, icons
26 KB; SDRAM image 295 KB (the original copies 5 MB), ITCM 19 KB; 256 KB heap at `0x80400000` **[P]** (link map). Code
in `src/ui/gp150` (the same on the pedal and the PC): `gp_app.c` (navigation), `gp_ui.c` (screens), `gp_model.h` (what
the board provides). Board: `display.c` (48-line bands, transposition), `lcd.c` (eDMA channel 7, DMAMUX 80), `fx.c`.

Lessons: with `LV_DRAW_SW_SUPPORT_AL88` off, LVGL 9.2.2 does not link. The first test screen ignored the drawings and
the rules (E0 edited a parameter): a new screen, even a test one, starts from `ui_navigation.md`.

**On the pedal (owner, 2026-12-12):** screens, audio and effects work. Requests: larger chain blocks with scrolling and a
smaller font in the parameters (done: 5 blocks of 56×42 with icon and name, values in 20 px, parameter rows of 57 px).

### 2. Home screen and editing, on the four effects

1. Input: turning E0 = highlight, press = click (key 10, PARA), hold 0.5 s = on/off with a bar; BACK goes back, held goes
   home; E1–E3 on the active row.
2. Home and editing as in the drawings, parameters in two rows of three with an active row.
3. One effect at a time: the chain shows the four (DRV, MOD, DLY, RVB) and turning one on turns the other off.
4. Extend the simulator and `emu_waveod.py`.

Done when the owner browses, turns on and edits with E0, BACK and E1–E3 only, and the sound responds.

### 3. Chain with several effects at once

1. Engine: process several modules in series. Each menu has fixed windows, so **one effect per menu** runs without
   relocation.
2. DSP budget: add each entry's cost and refuse what goes over 100, as the original does.
3. Chain screen: 12 slots, icons, block bar, move (hold E0) and delete. EDIT opens it. Split and parallel come later.

**State (2026-12-12): done.**

- The four effects are loaded at boot and processed in chain order, each with its own on/off.
- **One editing screen only** (owner, 2026-12-12), opened by EDIT: the chain strip on top (12 slots, scrolling) and the
  block below. E0 on a block shows its values, a click selects it; hold picks it up, turn moves, press drops, BACK cancels
  and **footswitch A deletes** (red LED lit). The last effect cannot be deleted; clicking an empty slot brings back the
  first missing one. No back arrow on screen.
- On the home screen the chain is **only shown** (owner, 2026-12-12); E0 alternates between the menu and the preset. A bar
  under a block marks the selected one (knobs and footswitch A).
- **Home screen** (owner, 2026-12-12): the whole chain in two rows of 6; the footswitches browse presets.
- Checks: the output matches the factory modules chained in `core/emu.py`, in the screen's order and bypasses.
- DSP: catalogue costs add to 24 of 100. **To measure on the pedal:** the worst block with all four on.

### 4. Models

Browse the factory library (category, type, model), load and hear at once.

**State (2026-12-12): proven on the pedal** (`s4`). The owner: everything worked as expected (audio, load with heavy
blocks, changing models, CAB, presets from the footswitches). The worst DSP block was not measured.

- **One block per library menu** (PRE WAH DRV NS AMP NR CAB EQ MOD DLY RVB VOL), each with a model loaded at boot; the
  factory chain starts with NR. NS has no model (needs a capture): it stays off.
- Models per block: PRE 23, WAH 4, DRV 26, AMP 58, NR 3, CAB 35 (cabinets of section `e`; one engine, `Init` gets the
  response's pointer), EQ 4, MOD 17, DLY 14, RVB 11, VOL 1. The firmware groups them by type.
- Models screen (click on the name): columns block, type and model. E0 or E3 change the model (loads 150 ms after
  stopping, muted, with default values), E2 jumps type, E1 changes block; click confirms, BACK or EDIT restore the
  previous one with its values. Footswitch A turns the block on right there.
- **DSP:** only blocks that are on are added; a block is not turned on, nor a model loaded into an on block, if it would
  pass 100 (`NO DSP` at the top). CAB counts once (the module runs once, mono).
- Checks: each model is loaded by the firmware itself in its window and audited (it only touches the windows, the stack
  and the arguments); the chain output matches `core/emu.py`.
- **To measure on the pedal:** worst DSP block. In the emulator, even when off, the most expensive DLY, RVB and DRV take
  122 k, 83 k and 62 k instructions per 64-frame block (a block has 800 k cycles): if time runs out, skip `Process` of
  off blocks without a tail.

Lessons: the emulator's `symbols()` cleared bit 0 of variables too; the return marker (`0x3fff0`) fell inside large
effects' code and cut `Init` (now `0x7fff0`).

### 5. Presets, saving and footswitches

**Owner's decisions (2026-12-12):** waveOD's preset format; audio keeps playing while saving; footswitches: tap A/B as
they are, holding B 1 s on the home screen toggles preset/stomp, A+B stays on update until GLOBAL and tuner exist; a MIDI
command to enter update mode. After `s5`: the **number is the preset** and **A, B, C, D are the scenes**; the footswitches
step number by number; the editor follows waveOD's model (whole chain in two rows from IN to OUT, block bar, three
parameters with page arrows: the pages are of parameters, not of the chain).

**State (on the pedal since `s7`; 131 emulator checks and power cut in the simulator):**

- 240 presets, 4 scenes each, in waveOD's own format (`fw/wv_preset.c`) and log store (`fw/wv_store.c`), at
  `0xD00000`–`0xD80000`. It only writes if the area holds what this firmware left.
- Scene: blocks on/off and the values changed after choosing a scene (waveOD's rule). The `C1`..`C4` button goes to the
  next. The saved scene is the one that comes back on load.
- `tools/gp150/presets.py` converts `.prst` files on the PC into this format; the file fills all four scenes.
- The separate factory bank (120 in waveOD) was not made.
- **Proven on the pedal (2026-12-12):** `s5` saves and reads back after a restart; `--enter` enters update mode through
  the own firmware's MIDI; `presets.py send` writes the 12 `.prst` on `s7`.
- Lesson: `s6` refused to save over the area left by `s5`. When changing a format in flash, prove it in the emulator
  starting from the area the previous build leaves.

**Stomp (`s8`):** holding B 1 s on the home screen (or the mode button) toggles preset / stomp; the mode is saved. Each
footswitch turns all the blocks given to it on and off. The blocks belong to the preset, in CTRL 1 / CTRL 2 of waveOD's
format; with nothing given, A = DRV and B = DLY. Assigning: menu → CONTROLS, choose the block with E0 and step on A or B
(a click cycles none, A, B, both); SAVE writes it.

**Open:** changing scene by footswitch (undecided). In stomp mode one only goes back a preset by footswitch (hold A).

### 6. Menu, global, tuner, meters

**State (2026-12-12, `s8`; 169 emulator checks).** Made without the owner: the choices are proposals.

- **Menu** (top bar button): CHAIN, TUNER, PRESETS, CONTROLS, GLOBAL.
- **EDIT ^** (full editor): all the block's parameters in rows of three; E0 picks the row or ON, E1–E3 change the row,
  B goes to the next block, BACK returns.
- **Tuner:** menu, or A + B pressed and released before 1 s. Mutes the output; E1 changes A4 (430–450 Hz); BACK, E0 or a
  footswitch leaves. waveOD's YIN on the input at 24 kHz (`model/tuner.c`, `PITCH_RATE=24000`): 57 Hz to 1.2 kHz.
- **GLOBAL:** settings saved on leaving the screen, in the preset store (record 2 of the map type).
- **A + B for 1 s still is the update.**
- Meters: IN, OUT and DSP at the top.

**To check on the pedal:** the tuner with the guitar (reading, stability, whether the screen keeps up), low brightness,
CPU load with the tuner open, saving of settings.

### 7. Bluetooth

**State: on the pedal.** `s13` showed the blue sign; `s14` adds the two external inputs the original adds (the phone's
audio came out); `s15` treats the module's state as levels (green = connected) and lights the BT LED (910 host checks,
190 emulator checks). The owner saw green and the LED lit. Details and protocol in [bluetooth.md](bluetooth.md). Out:
MIDI over BLE.

**2026-12-13, owner's test on `s15`:** saving and restarting works, but boot went back to the first preset; converted
presets ok (scenes still to test); stomp opened with no visible way to choose the blocks (the original takes up to 4 per
switch); the GLOBAL key did nothing; the GLOBAL menu had few options that matter; the editor did not show DSP use. `s16`
fixes: the preset in use is saved 2 s after changing, GLOBAL key, clickable A / B stomp cards (open CONTROLS, up to 4
blocks per switch, with the categories on the card) and `DSP n%` instead of the fixed "120 BPM" (196 emulator checks).

**2026-12-13, GLOBAL menu.** The owner checked `s16` (everything worked) and chose, from the original's GLOBAL
([original_screens.md](original_screens.md)): 1 cheap items, 2 output, 3 tap tempo, 4 global EQ, reusing what waveOD
already has. Left out: input level, MIC/PHONES and EXP.

| Group | State |
|---|---|
| 1. GLOBAL as a list (E0 item, E1–E3 values): display (brightness, screen off), footswitches, A4, Bluetooth, about, reset, update | `s17`: 205 emulator checks; **check on the pedal** (screen off, reset) |
| 2. Output R stereo / mono, No CAB L/R (item OUTPUT) | `s18`: 212 checks; the owner proved No CAB L/R on the pedal; **stereo / mono left** |
| 3. TAP / BPM | `s20`: implemented (225 checks), on the pedal; **not tested by the owner** |
| 4. Global EQ | to do |

`s19`: GLOBAL cards with waveOD icons (`tools/mkicons.py`: new `g_bt`, `g_reset`, `g_update`), no "E1 · ..." on the values
and no footer; the meters no longer draw over GLOBAL. The GP-150's LVGL heap went from 256 to 512 KB: in the simulator
(64-bit pointers) 1 KB was left, the icons did not show and drawing hung.

`s20`, group 3 (tempo): BPM per preset (waveOD's format, 40..300, 120 if not saved); item **TEMPO** in GLOBAL (E1 BPM, E0
click = tap); in stomp mode a footswitch **with no block** becomes TAP and its LED blinks on the beat. The tap is waveOD's
(interval between two taps). The **Sync** parameters show; with Sync on, the time / rate is a note division (1/1 .. 1/16,
starts at 1/4). The link is `f2 = 0x1N` of the time parameter (N = index of Sync); the `M` of the Sync's `f2 = 0x2M` is not
reliable (Vintage Rack, Dual Echo). Measured in `core/emu.py`: the delays give the 11 divisions exactly (Vintage Rack adds
4 ms), Dual Echo on both times, and every PRE and MOD modulation with Sync follows `beat_ms` (A-WAH too; only its free
scale is not in Hz). The delay goes up to 4 s: 1/1 below 60 BPM stays at 4 s. When measuring a delay, wait 1 s after
`Init`: the time glides to the value.

Output, as the original does it (V1.1.1, settings block at `0x2025ab34`; `+0x1B` = Output(R), 1 stereo / 0 mono; `+0x1C`,
`+0x1D` = No CAB L, R): "Mono" copies L to R at the output (`0x1ec4a`). With one side without cabinet, CAB leaves its
place in the chain (`0x1e770`) and runs **after all effects** (`0x1e7a6`), restoring the channel without cabinet; with
both, it does not run. Keeping the channel at CAB's place (what waveOD does) would not work: EQ and almost all factory
modulations are mono (copy L to R; measured on all models), and DLY / RVB partly.

Survey of waveOD (paths in `src/`):

- **No CAB L/R:** `engine/chain.c`, `run_in_place`.
- **Tap tempo:** `ui/footswitch.c`, `footswitch_tap`: BPM = 60000 / interval between taps; below 30 starts over; limited
  to 40..300. `model/tempo.c` chooses between preset and global BPM. `model/rig.c` shows the synced parameter
  (`f2 = 0x1N`, index 0..10, `param_sync_divisions`).
- **EQ:** `dsp/global_eq.c` + `dsp/biquad.c` (low cut, shelf, 4 peaks, shelf, high cut, level; the curve in
  `global_eq_response_db`), parameters and ranges in `fw/globals_format.h` / `globals_default.c`, steps in
  `model/globals.c`, screen in `ui/screens/scr_eq.c` (480×272, touch, FFT). Reuse the DSP, ranges and curve drawing; the
  screen is redone for 320×240 and encoders (E0 stage, E1–E3 frequency / Q / gain, click turns the stage on).
  **Attention:** the filters are computed for 44.1 kHz (`INV_FS`) and the GP-150 runs at 48 kHz: make the rate a
  parameter. Measure the cost of the 8 stages on the pedal.

### 8. Free chain: repeated blocks

**State (2026-12-14): implemented, checked in the emulator; to be proven on the pedal.**

- Each of the chain's 12 places takes a block of **any** menu, several of one too. The factory chain no longer has the
  NS block (it has no model), so one place is free. A click on a free place (or on a block with no model) opens the
  models screen for a new block: it starts with the menu of the selected block, **E1 goes through the menus**, a click
  keeps it, BACK leaves the place empty. Delete is as before and frees the block's memory and footswitch assignments.
- Several blocks of a menu are numbered (`DRV 1`, `DRV 2`), by their order in the chain. Each has its own model,
  values, scene values and footswitch.
- **Moving modules** (`engine/gp150/reloc.c`): a factory module is linked for its menu's window and has no relocation
  table. Every address it holds is inside one of its three windows, as a `movw` / `movt` pair (a few as literal words;
  none in the constants), and moving those is enough. `tools/gp150/check_reloc.py` proves it on the whole library: 162
  models, 6 rounds of values and addresses each, output bit by bit the same as in the factory window and no access
  outside the new ones. Run it again for another firmware version or after touching `reloc.c`.
- **Memory** (`fx.c`): a block takes its menu's factory window when free, so a chain with one of each runs where it did;
  else the first free place of the pools: code `0x20000..0x78000` (ITCM; the app is now limited to `0x20000`), state
  `0x20204000..0x20258000` (OCRAM), buffers `0x80500000..0x81f00000` (the write-back SDRAM). Code and state keep the
  window's address within 1 KB, the buffers within 64 KB.
- **Limit: OCRAM.** It is taken by window size: CAB 70 KB, PRE and MOD 57 KB, NR and WAH 17 KB, the others 3 KB or
  less, of 336 KB. With one of each in the chain 108 KB are left: one more CAB, PRE or MOD, not two. Blocks that are
  off keep their memory. A menu that does not fit is passed over by E1 (`NO MEMORY` if none does). A preset that does
  not fit (made elsewhere) loses its last blocks.
- Presets: same format (each slot already had its menu). Older presets load as they were. An **older** firmware reading
  a preset with repeated blocks does not load the blocks whose menu is not their slot's.
- Checks: 246 emulator checks (several of a menu loaded by the firmware itself, output against `core.emu` in the factory
  windows; a second drive added, turned and deleted from the screen); 132,088 unit checks.

Possible next step: take OCRAM by what each model uses (`core/emu.py` `ram_used` measures it) instead of the menu's
window, which would fit more blocks.

## Cautions

- Flashing the GP-150 has permanent authorization and needs no asking (owner, 2026-12-12), screen changes included: flash
  after the checks pass, warn to turn the volume down and show the screen image. Never flash a GP-180.
- Going back: flash `.local/gp150/firmware/GP-150_V1.1.1_base.bin`, never the manufacturer's image. Rescue: power on with
  A+B+PARA.
- "did not come back in normal mode (USB: None)" after flashing is expected in some cases; `0187` means the firmware fell
  back (`flash_pedal.py` without `--enter` recovers).
- Commit only when the owner asks; no push; no attribution lines.

## Prompt for a new session

```
Let's continue the own firmware of the GP-150 (waveOD port). Talk to me in Portuguese.

Repository: Matribox/waveod, branch feature/device-gp150-v050. Read docs/gp150/README.md, interface_plan.md (stages 5 to 7,
the 2026-12-13 notes and "Cautions"), ui_navigation.md, bluetooth.md and original_screens.md.
Code: src/board/gp150 and src/ui/gp150. Tools: tools/gp150 (paths.py says where the files outside git are).
Documentation in docs/gp150 is in English; screen texts go through the i18n catalogue (docs/i18n.md); screenshots stay in
.local.

The next planned item is the global EQ; what is still untested is under "Pending" at the top of interface_plan.md.

Cautions: you may flash the GP-150 without asking (after the checks; warn me to turn the volume down); never flash a
GP-180; to go back, only the base image; commit only when I ask, no push. The address, size and screen of each item of the
original are found in the emulator (tools/gp150/core/uiemu.py). When done, record in the document what was proven.
```
