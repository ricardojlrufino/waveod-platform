# USB audio interfaces on the box

What was found with each interface on the box (Amlogic S4, S905W2, kernel 6.18.55-meson64), measured on 2026-12-22.

## Summary

| | GP-150 | Pocket Master | Momix-Cab | Box AV output |
|---|---|---|---|---|
| Link | USB high speed | USB full speed | USB full speed | on board (`aq222`) |
| Clock | its own (ASYNC) | follows the box, both directions (ADAPTIVE) | output ADAPTIVE, input ASYNC | the box's |
| Rate | 48 kHz | 44.1 kHz only | 48 kHz | 48 kHz |
| Box USB defect | not seen | input and output | output (by ear) | does not apply |
| State | the most reliable | set aside | with reservations | clean, but quiet |

## The box USB defect (full-speed interfaces)

The box's USB controller can get into a state where it repeats old data on full-speed audio interfaces. It sounds like a
drive pedal or grit on the sound. It is not in the effects engine: a plain tone played with `aplay`, with `wavebox`
stopped, comes out distorted too.

### What it looks like

Measured on the Pocket Master.

| Direction | Signature | Rate |
|---|---|---|
| Input (card to box) | one wrong sample in each 1 ms packet, an exact copy of the sample 94 frames before (376 bytes, 2 x 188) | about 870 to 990 per second |
| Output (box to card) | about 22 bytes at a packet boundary replaced by the data from 188 frames before (752 bytes, 4 x 188) | about 780 to 840 per second |

On the output, a tone gets copies of itself every 1,000 Hz. In one occurrence they were 21 dB below the tone and in
another 36 dB below; with no defect they are 76 to 94 dB below.

The same tone on the same Pocket Master, plugged into a PC, was clean.

### When it happens

- The trigger is **unknown**.
- It came back 13 minutes after a boot, with nothing plugged or unplugged.
- Turning the USB port off and on by software did not bring it on.
- Once, on the input, it went away by itself within about 2 minutes.

### What clears it

| Action | Clears it? |
|---|---|
| Restarting `wavebox` | no |
| Unplugging and plugging the interface again | no |
| `waveboxctl usbreset` (unbind and bind `xhci-hcd`) | yes: input 874 to 10 wrong samples per second, output -36 to -94 dB |
| Rebooting the box | yes |

`usbreset` takes about 15 to 20 s. Every USB device leaves and comes back, the panel's serial line too. It is a way
around the defect, not a fix: the defect comes back.

### What did not help

Tried with the output tone:

- `snd_usb_audio` with `lowlatency=0` or `use_vmalloc=0`;
- different `aplay` period and buffer sizes;
- a test kernel with knobs in `xhci` for full-speed isochronous output, tried **with the defect present**: splitting each
  packet in TRBs of 4, 16 or 64 bytes; copying each packet to an aligned buffer of its own; other values of Max Packet,
  Max ESIT Payload, Average TRB Length and Max Burst in the endpoint context.

The device tree binds the controller as `generic-xhci`. Armbian's patch for this SoC calls the node `crg_xhci`, which
suggests a Corigine controller rather than a Synopsys DWC3 (not confirmed). Do not force `snps,dwc3` on it. No report of
this defect or fix for it was found.

### Not tried

- **A USB 2.0 hub.** The box would talk to the hub at high speed, the mode in which the GP-150 showed no defect. This is
  the most promising test left.
- The box's other USB port.
- The vendor's kernel driver.

## GP-150

- Played the test tone clean while the controller was already in the bad state for the other interfaces. The tests were
  short: long sessions are not proven.
- `wavebox` uses input 7 and outputs 5/6 (the pedal's "USB Loop" block). See [guia.md](guia.md).

## Pocket Master (Sonicake)

- 44.1 kHz only: `wavebox` converts it, with the AV output on or alone.
- Sends what it receives back into its USB input, about 52 ms later (seen with `AV=also`).
- Had both forms of the box USB defect, above. Set aside for now.

## Momix-Cab (JOYO)

- **The input clips before the box.** The raw level reaches 0 dB and the interface's red LED lights even with medium
  picking. The capture volume had no effect (at 0%, -28 dB, the signal still reached 0 dB). No gain in the box can mend
  this.
- Its output distorted with the test tone on the box. Judged by ear only; not tried on a PC or after `usbreset`, and its
  input was not checked for the defect.

## Box AV output (`aq222`)

- Clean in every test.
- Quiet: the DAC is already at 0 dB and it is a line output, with no headphone amplifier. `waveboxctl avgain 2` raises it
  by software (+6 dB), with the peaks rounded off.
- A queue of 160 frames (`OUTFILL`) adds about 2.6 ms; no xruns in a 60 s test.

## Trying a new interface

1. Stop the engine: `waveboxctl stop`.
2. Play a clean tone, at about -20 dBFS, straight to the card: `aplay -D plughw:NAME tone.wav` (`NAME` from
   `cat /proc/asound/cards`).
3. Listen for distortion. To measure it, record the interface's output on a PC: copies of the tone every 1,000 Hz are
   this defect.
4. If it is there, run `waveboxctl usbreset` and try again.
5. Start the engine: `waveboxctl start`.

Treat full-speed interfaces as at risk on this box. That conclusion rests on only two of them. `cat
/proc/asound/NAME/stream0` shows the speed and the clock mode.
