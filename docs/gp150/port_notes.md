# waveOD on the GP-150: board study and port notes (started 2026-12-06)

Goal: use waveOD (open firmware of the Matribox II Pro / QME-200, MIT) as the GP-150 firmware, running the GP-150's own
effects at 48 kHz. The first study was **read only**: the V1.1.1 app booted in emulation with every peripheral write
recorded (`tools/gp150/trace_boot.py`), disassembly of the app and of the bootloader dumped from the pedal, and reading
of waveOD's code.

Marks: **[P]** read in the binary or the trace; **[I]** inferred; **[D]** unknown. Nothing is confirmed on the pedal
unless stated.

## Verdict

**Feasible, and the board is closer to the QME-200 than expected.** Hardware risk is low to medium. The large cost is the
**interface**: waveOD's screens are 480×272 with touch; the GP-150 has 320×240 and, from what the app shows, no touch.

## Boot, update and going back

The bootloader (`0x60002a60`) does, in this order **[P]**:

1. Reads three keys. If all three are pressed, waits, checks again and enters update mode: footswitch A (GPIO3.2),
   footswitch B (GPIO3.3) and the **PARA** button (GPIO2.26), active low.
2. If the word at `0x400a4000` is `0x5a5a5a5a`, enters update mode (the same address and value waveOD uses).
3. If `0x60038000` starts with `0x5a5a5a5a, 0xffffffff`, copies the app's two images (ITCM and SDRAM) and jumps;
   otherwise runs the update program (`0x60006000`, "Firmware Update/Restore").

The bootloader **does not check the app's CRC**: only the mark counts. In the update file the first word is `0xffffffff`
and in flash it is `0x5a5a5a5a` **[P]**, so the update program writes the mark **[I]** (an interrupted update has none).

The header of section `b` has the same format as the QME-200 MCU header that `tools/mkfw.py` writes: `FF×8`, version
(`V111`), 0, and (flash offset, size, destination) of the two images **[P]**.

**Rescue confirmed on the pedal by the owner (2026-12-06):** powering on while holding **footswitch A + footswitch B +
PARA** opens the update screen. The path does not depend on the app.

## Update file (HTFW)

A container with a model name, a CRC-16/MODBUS of the whole file and section records `b`..`h` (each with its CRC,
flash address, offset and length); V1.1.1 packs the payload with LZO1X-1 (`tools/gp150/core/htfw.py`). Sections: `b` the
application (flash `0x38000`), `c` factory presets (`0x740000`), `d` effect library (`0x800000`), `e` cabinets
(`0x9c0000`), `g` the Bluetooth SoC, `h` the power controller. The update over USB MIDI is in
`tools/gp150/core/flash.py`; `tools/gp150/flash_pedal.py` is its command line. Sending only what changed:
[partial_update.md](partial_update.md).

## Buttons and controls

Scanned every 10 ms; active low. Key bits, confirmed on the pedal by the owner (2026-12-06):

| Bit | 0 | 1 | 2 | 3 | 4 | 5 | 8 | 9 | 10 |
|---|---|---|---|---|---|---|---|---|---|
| Key | DRUM | BT | GLOBAL | SAVE | EDIT | BACK | footswitch A | footswitch B | PARA |

Bits 0–5 come from an external chip (a shift register); 8 = GPIO3.2, 9 = GPIO3.3, 10 = GPIO2.26, 11 = GPIO1.19,
12 = GPIO1.20 (11 and 12 not identified). PARA is the push of the first encoder. Four quadrature encoders (ENC1–4) and
the VOL potentiometer on ADC1.

## Board: waveOD (QME-200) × GP-150

| Item | QME-200 (what waveOD expects) | GP-150 | Missing |
|---|---|---|---|
| CPU, clocks | RT1062 at 600 MHz | same family; CCM/ANATOP written by the app **[P]** | check the SAI and UART clock trees |
| SDRAM | 32 MB, set up by the bootloader | 64 MB, configured by the bootloader's DCD (41 writes to SEMC) **[P]** | nothing |
| Flash | 8 MB | W25Q128, 16 MB (proven on the pedal) | waveOD's offset map is all QME's |
| ITCM/DTCM/OCRAM | 480/32/512 KB | the same **[I]** | nothing |
| Pins | 166 IOMUXC writes | 162; **80 identical**, 58 with another value, 24 only on the GP **[P]** | the GP's table (done: `board_v111.h`) |
| ADC | 3 × ES7243E | **1 × ES7243E** at `0x10`, master, software I2C on **GPIO3.4 (SCL) / GPIO3.5 (SDA)** **[P]** | a second variant at `0x13` (see the pedal test); both in `board_v111.h` |
| DAC | 2 × ES8156 (`0x08`, `0x09`) | **1 × ES8156** at `0x08` **[P]** | nothing |
| SAI1 | slave, 3 RX lines, 2 TX | **same register sequence**; 3 RX lines, **1 TX** **[P]** | what is on RX lines 2 and 3 |
| Audio DMA | channels 0/16, 6 inputs, 4 outputs, 2×64 frames | channels **10/26**, 6 inputs, **2 outputs**, 2×64 frames **[P]** | nothing |
| Input | guitar = ADC0 pair, fixed filter before the chain | same arrangement: words 0/3 are the guitar, filter at `0xd7c8` **[P]** | compare the filter coefficients |
| Scale | ÷ and × 980586112 | **the same constants** (`0x1e1f8`) **[P]** | measure the total gain |
| Screen | 480×272, eLCDIF, XRGB8888, ST7701S | **320×240, ST7789 on LPSPI4** with DMA (channel 7), RGB565 **[P]** | done |
| Backlight | PWM1 SM2 | PWM2 SM0 on GPIO_B0_06 **[P]** | polarity and frequency |
| Touch | GT911 | the app talks to no touch controller **[I]** | confirm on the unit |
| Keys | 14 on a shift register | 6 on a register (load GPIO2.21, clock 2.11, out 2.25, in 2.24; routine `0x22518`) + 5 direct **[P]** | — |
| Footswitches | 4 + bank ± | **2** | scenes with 2 switches |
| Encoders | ENC1–4 through XBARA1 | ENC1–4 **programmed identically**; only XBARA1 (pins) differs **[P]** | nothing but the table |
| LEDs | RGB through the register | routine at `0xcd29` **[I]** | map bits and colours |
| Pot / EXP | ADC1 through ADC_ETC | ADC1 through ADC_ETC, other channel chains **[P]** | which channel is what |
| TRS MIDI | LPUART1 31250 | LPUART1 31250 **[P]** | confirm the connector |
| Bluetooth | — | JieLi SoC on SPI ([bluetooth.md](bluetooth.md)) | — |
| Power / PD | — | PD controller on LPUART5 (section `h`); GPIO2 bits 7, 13, 22, 23 touched early **[P]**, function **[D]** | repeat the original's states |
| USB | USB1 controller, audio 44.1 kHz | same controller **[I]**; audio 48 kHz, 6 inputs / 4 outputs | descriptors and 48 kHz (done in the build, see [usb_loop.md](usb_loop.md); not tried on the pedal) |

## GP-150 effects in waveOD's engine

- **Same calling convention**: `Process(io, 64, knobs, aux, &enabled, &beat, extra)`; `Init` gets `60000/BPM` (CAB and
  NS: the pointer to the IR or capture) **[P]**.
- Factory modules are linked at fixed addresses, with no relocation table. Each menu has its own code, OCRAM and SDRAM
  window (a 12-entry table in the app's OCRAM data, `tools/gp150/core/app.py`), so one effect per menu runs without
  relocation; two of the same menu need their references patched.
- The effect library (section `d`) starts with a checksum and an index of 12 menus (PRE WAH DST NS AMP NR CAB EQ MOD DLY
  RVB VOL); each entry has its code, `Init` / `Process` addresses, name, category, DSP cost (the sum over the chain must
  not exceed 100) and parameters (min, max, step, default, tempo-sync and display format)
  (`tools/gp150/core/library.py`).
- waveOD's pools are at QME addresses; they have to be redefined.

## 44.1 → 48 kHz

The GP-150 effects are already 48 kHz. In waveOD, these assume 44.1 kHz (files with `44100`, `AUDIO_RATE` or `MODFX_FS`
in `src/`): USB audio, the engine (cab IR, mic, modulators, drums, latency, NAM), screens (EQ, looper, latency,
analyzer) and its own blocks (reverb, delay, synth, spring, plate, chorus...). The port uses the GP-150 effects, so the
own blocks stay out at first; USB, engine and screens are the mandatory list.

## Interface: the main cost

waveOD's `ui/screens` and `ui/widgets` are built for touch at 480×272 in 32 bits. On the GP-150: 320×240, RGB565,
encoders and buttons. `model` and `engine` can be reused; the screens have to be written again (`src/ui/gp150`).

## User data

Writing only section `b`, the others stay where they are **[I]**: factory presets (`c`), effects (`d`), cabinets (`e`),
the user area from `0xb44000` and the NAM captures from `0xb48000`. The `.prst` of the original is 1128 bytes
(`tools/gp150/presets.py` converts it). The original editor stops talking to the pedal while the own firmware is
installed.

## Risks

| Risk | Mitigation |
|---|---|
| Own app hangs before accepting an update | footswitches A + B + PARA at power-on (confirmed); watchdog and fault write `0x400a4000 = 0x5a5a5a5a` and restart |
| Wrong power, relay or mute pin | repeat the trace's tables before understanding each pin |
| Update writes outside what is expected | image with only section `b` changed, checked against the base; never below `0x38000` |
| Loud noise at the output | low volume when testing; DAC only after SAI is stable |

## Stage 2: minimal firmware

### Test on the pedal (2026-12-06, first version) and fixes

- Flashed, started and passed audio on both sides; A+B returned to update mode **[P]**.
- Both LEDs solid red: commands to the input converter without acknowledge (cause below).
- High volume and **very loud noise at the output when restarting** by A+B.
- Second version (proven later): mutes before restarting (DAC volume, pins back to 0), -12 dB, LED B shows which codec
  failed. The noise went away **[P]**.
- LEDs: bit 0 = red of footswitch A, bit 3 = red of B **[P]**.

### Two input converters (cause of the LED)

The second version on the pedal: clean audio on both sides, keys ok, LED B blinking 8 times (8 or more ADC commands
without acknowledge) **[P]**. The app probes address `0x10` and, with no answer, uses `0x13` with another sequence of 13
writes (`0x481c`..`0x4866`; init at `0x33ba`) **[P]**. The owner's pedal is therefore the `0x13` variant **[I]**. The
emulator always answered at `0x10` and hid the second variant: trace both (`trace_boot.py --adc2`). The third version
does the same probe as the original.

**Stage 2 done (confirmed by the owner on the pedal, 2026-12-06):** LED A blinking, LED B dark (all commands
acknowledged), the same after power cycling, clean guitar on both sides and no noise on A+B.

### Description of the first version

- Writes `0x400a4000 = 0x5a5a5a5a` in the first instruction. The bootloader only reads that word **[P]**, so any restart
  of the app (watchdog, fault, A+B) lands in update mode; power cycling runs the app again **[I]**.
- From the `qme200` board it reuses clock, time, watchdog, I2C and MPU.
- LEDs (second version): A blinks with audio running and stays on if it stops; B lights with a key pressed, otherwise
  shows unacknowledged codec commands. **A+B for 1 s** returns to update mode.
- LEDs: the shift register byte (load GPIO2.21, clock 2.11, out 2.25, in 2.24, latch **2.14**) lights at 0 the RGB LEDs
  of footswitch A (bits 0–2) and B (bits 3–5) **[P]** (colours not identified).
- Pins the original leaves high, in order: GPIO2.13, GPIO1.27, GPIO2.22, 2.7, 2.1, 2.23 **[P]**; most functions **[D]**.

### Build, check, flash (from the repository root)

```sh
P=.local/venv/bin/python; L=.local/gp150
$P tools/gp150/trace_boot.py "$L/firmware/GP-150 Firmware V1.1.1.bin" $L/work/trace.pkl
$P tools/gp150/trace_boot.py "$L/firmware/GP-150 Firmware V1.1.1.bin" $L/work/trace2.pkl --adc2
$P tools/gp150/gen_board_h.py $L/work/trace.pkl $L/work/trace2.pkl src/board/gp150/board_v111.h
ATFE_ROOT=<arm toolchain> cmake --preset fw && cmake --build --preset fw --target gp150-min
$P tools/gp150/pack_waveod.py $L/firmware/GP-150_V1.1.1_base.bin build/fw/gp150-min.elf $L/images/waveod.bin
$P tools/gp150/emu_waveod.py $L/images/waveod.bin build/fw/gp150-min.elf $L/work/trace.pkl $L/work/trace2.pkl screen.png
$P -u tools/gp150/flash_pedal.py flash $L/images/waveod.bin --yes --enter
```

The packer keeps section `b` with the base image's size (the rest `0xff`): the updater erases and writes the same as
always. The emulator does **not** run the delay loops or the clock switch (Unicorn gets register reads inside IT blocks
wrong).

## Stage 3: screen (2026-12-06)

What was read from the original **[P]**:

- ST7789 on LPSPI4 with a 132 MHz root (PLL2 / 4) and SCK 66 MHz; D/C = GPIO2.1, reset = GPIO2.7 (high 1 ms, low 10 ms,
  high 20 ms). Routines: reset `0x2fb88`, init `0x2fbf0` (23 commands, `lcd_v111` in `board_v111.h`), window `0x2f928`,
  send `0x2fe40`. No wait after `0x11`; 50 ms before `0x29`.
- `MADCTL = 0x40`, with the screen sideways: the app transposes the image, **panel column = y and row = x** (320×240).
- Backlight: PWM2 SM0 output A, 2 kHz; the app's brightness 100 gives `VAL3 = 16441` (93.8 %). More brightness = more
  time high **[I]**. The `OUTEN` bit (`0x100`) comes from the data sheet: the trace shows 0 in that write **[D]**.
- The app sets `RAMCTRL` to little-endian (`00 F8`) and swaps bytes in the driver; ours uses `00 F0` and 16-bit frames.

The first trace only had the first byte: the driver gave up because the emulator did not answer the LPSPI4 status (fixed
in `trace_boot.py`).

**On the pedal (confirmed by the owner, 2026-12-06):** screen lit, orientation, colours and brightness right; key map as
above. The audio came up mute and returned after power cycling: `audio_stop` (A+B) zeroes the ES8156 volume (register
`0x14`), the chip keeps the value without a power cut and the original app never writes that register (only
`0x13 = 0x10`). Fix: at start, `0x14 = 0xBF` (0 dB by the data sheet **[I]**). With the fix the audio came back without
power cycling (confirmed by the owner). **Stage 3 done.**

## Stage 4: one factory effect (done on the pedal, 2026-12-07)

`src/engine/gp150/fx.c`: one effect at a time, read from the library in flash (section `d`, XIP `0x60800000`) and loaded
into its menu's fixed windows, without relocation: **Green OD**, **G-Chorus**, **Pure** and **Hall**.

What was read from the original **[P]**:

- The guitar is mono: RX words 0 and 3 are two gains of the same signal, mixed before the chain; the result goes equally
  to both channels. Ours does the same and divides by 980586112.
- `FPSCR = 0x03000000` (`0x301b8`); `Init(knobs, &beat_ms)` and `Process(io, 64, knobs, aux, &enabled, &beat_ms,
  extra)`, with `aux` equal to the input. The loader (`0x410c`) only copies code and constants; ours also clears the
  windows before `Init`.
- The firmware's `.bss` moved to `0x20258000`, after the windows.

Answered **[D]** "does any module read the app's RAM": **no**, for these four (access audit in `emu_waveod.py`).

Emulator traps: Unicorn's Cortex-M7 lacks double-precision VFP (the ARM "max" CPU is used, replacing the few M-profile
instructions); a memory hook without a code hook changes the result in IT blocks.

**First flash: restarted by itself into update mode (2026-12-06).** The bootloader's `FCFB` block declares **8 MB** to
FlexSPI (`sFlashA1Size = 0x800000`) and the library starts at 8 MB: reading `0x60800000` is a bus fault **[I]**. The
original app writes `FLSHA1CR0 = 0x4000` (16 MB) at boot **[P]**; `fx_setup` now does the same. The emulator did not
catch it because the flash was always fully mapped: it now gives the library only after that write. The screen shows the
record of the last fault (cause, PC, CFSR) if the pedal was not powered off.

**Second flash (owner's report):** screen and effects load; Chorus sounds good, Hall low, Pure almost inaudible, **Green
OD mute** even when on; no noise; small click when switching.

- Cause of the level **[P]**: word 3 is word 0 multiplied by 10 (constant 10.01 at `0x1e87c`) and the original uses word
  3 divided by 10 until the envelope of word 0 reaches 154 M, crossfading to 0 (`0x1e4a0`). Running the original audio
  routine (`0x1ddd4`, PendSV) in the emulator, the dry signal comes out at the **level of word 0** with the volume at
  maximum; ours came out 12 dB lower.
- Fixed: same input mix, output at the original's level, ~2 ms ramp on switching.

**Third flash:** DST, DLY and RVB with a blown, hissing sound even when off; cause **[D]** at the time. A bench image was
made: SAVE switches the input (word 0 / mix / word 3), GLOBAL the output level.

**Bench reading on the pedal (2026-12-07):** the four modules produce signal (input -2 to -4 dB, output -2 to -5, NaN 0,
DSP 1 to 6 %), but Green OD and Pure are mute and G-Chorus sounds.

**Interrupted flash (2026-12-07, twice in a row):** USB dropped in the middle of section b, in the second the kernel
logged (`usb 1-8: USB disconnect`, `disabled by hub (EMI?)`, errors -71/-110) **[P]**: a physical link problem, not the
image. The pedal stays in update mode. Do not filter the flasher's output, or the `flash: FAILED` line is lost.

**Cause found (2026-12-07) [P]:** in the headphones, with the right channel inverted the Green OD sound appears: what was
heard was left − right. The original, every 10 ms (`0xcbb0`), with GPIO1.22 high **lowers GPIO1.27** 0.4 s after boot and
raises **GPIO2.5** 1.9 s later; GPIO1.22 low raises GPIO1.27 again (checked by running the task in the emulator). Our
firmware copied only the end-of-boot state, with GPIO1.27 high (mute). This explains Green OD and Pure mute, the low Hall
and the earlier level tests. Fixed (`audio_outputs_poll`).

**Confirmed on the pedal by the owner (2026-12-07), in the headphones:** output released, sound with the effect on and
off, all four effects clean, no hiss or clipping, good volume with the MIX input and output at -12 dB.

## Stage 5: VOL knob and encoders (proven on the pedal, 2026-12-07)

Read from the original app **[P, in emulation and disassembly]**:

- **VOL is a potentiometer on ADC1 channel 12**: the app's analog channel 0 (event table at ITCM `0x3380c`, handler
  `0x29e8c` → master volume `0x27080`). The value has 8 bits (12 bits `>> 4`) and the gain is `value / 255`, linear; the
  output goes there in steps of 0.0004 per sample (`0x1ebbc`). Filtered reading `(3·old + new) / 4` with a 16/4095
  dead band.
- Analog channels 1 and 2 (ADC1 10 and 8) go to the expression handler (`0x29e24`, `0x29e40`).
- Encoders: XBARA1 and ENC1–4 come from the boot trace (`xbar_v111`, `enc_v111`); 4 counts per click, and half a click
  still for 100 ms counts as one (`0xd94c`).

In the own firmware (`controls.c`): VOL sets the output level; in ranges with more than 200 steps (Time), clicks less
than 60 ms apart are worth 20 steps.

On the pedal (owner, 2026-12-07) **[P]**: VOL works; E1 on the screen is the PARA rotary button and E2, E3, E4 the three
knobs under the screen; turning right increases on all four. The owner's usual names: **PARA = E0** and the three knobs =
E1–E3.

## Errors in stage 2

- The trace lost the value of I2C writes to odd registers: the emulator returned the last bit as ACK. Fixed in
  `trace_boot.py`, not in the decoder.
- The codec's SCL/SDA were not outputs in the new firmware; emulation caught it before flashing.

## Working notes

- Going back: flash the base image (`.local/gp150/firmware/GP-150_V1.1.1_base.bin`), **not the manufacturer's**: the
  original app reformats the 100-slot NAM store of that base and erases the captures.
- With the pedal already in update mode: `flash_pedal.py flash IMAGE --yes` (`--enter` depends on the running app).
- **[D]**: whether the update program accepts a section `b` shorter than the original (avoided: the size is kept).
