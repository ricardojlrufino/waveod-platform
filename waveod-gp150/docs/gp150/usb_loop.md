# USB audio and the USB loop on the GP-150

The GP-150 build used to have one USB MIDI port and no audio. It now enumerates as an audio interface plus MIDI, with
waveOD's own USB stack (`src/usb`), the same one the QME-200 uses over the same ChipIdea controller
(`board/qme200/usb_dcd.c`). On top of the original's 6-in / 4-out channels it can carry a **USB loop**: the pedal sends the
guitar to the computer, a program there processes it (a NAM plugin, an amp simulator) and sends it back, and the signal
goes on through the pedal's own effect.

**Status (2026-12-16): builds, links and runs in the emulator; never tried on the pedal.** Nothing here was flashed.

## What changed

| File | Change |
|---|---|
| `src/board/gp150/usb.c` | no longer its own enumeration: `usb_device_init(GP150_USB_MODE)` (default `USB_MODE_8X6`; `USB_MODE_6X4` is the original's). The USB interrupt stays above the audio one (the isochronous endpoints are served from it) |
| `src/usb/usb_desc.c` | `USB_IDENT_GP150`: VID `0x84EF`, PID `0x0186`, "Valeton" / "GP-150", no serial number (what `tools/gp150` looks for); the audio and MIDI interfaces are the Matribox's, which the original GP-150's match (UAC 2.0, clock id 17, 24 bits in 4 bytes, MIDI on bulk 3) |
| `src/usb/usb_audio.c` | `USB_AUDIO_RATE` (44100 by default, 48000 here): the clock's rate and range, and the packets' frames per microframe |
| `src/board/gp150/audio.c` | `audio_irq` records and plays the USB channels (below) |
| `CMakeLists.txt` | `gp150-min` also builds `usb_device.c`, `usb_audio.c`, `usb_desc.c`; `USB_AUDIO_RATE=48000u`, `USB_IDENT_GP150` |

## Channels (48 kHz, 24 bits in 4 bytes; 16 bits on alternate 1)

| | 6 in / 4 out | 8 in / 6 out |
|---|---|---|
| recording 1 / 2 | the effect's output (L / R), or the guitar (dry) where GLOBAL > USB AUDIO says DRY | same |
| recording 3 / 4 | the effect's output | same |
| recording 5 / 6 | the final mix, before the volume | same |
| recording 7 / 8 | — | **the loop's send**: the guitar before the effect |
| playback 1 / 2 | mixed into the outputs after the effect | same |
| playback 3 | not used | **re-amping**: added to the guitar at the chain's input (the gate and the tuner hear it too), at unity |
| playback 5 / 6 | — | **the loop's return**: used only by a USB Loop block in the chain; ignored without one |

## The USB Loop block (where the loop sits in the chain)

The AMP menu lists a model **USB Loop** (type USB, id 0x04ff0001, one knob `Mix` 0..100, default 100). It has no module:
`fx.c` runs `audio_loop_insert` at the block's place in the chain. The send (recording 7 / 8) is the signal that reaches
the block; while the computer streams the return (playback 5 / 6), `Mix` of it replaces that signal. The loop is there and only there:
with no USB Loop block on in the chain the return is ignored (the guitar goes into the effect as always) and the send, recording
7 / 8, is the guitar. The blocks after the USB Loop (a gate among them, which listens to the chain's input, the guitar) go on
as usual.

Without a return (the computer not playing to the pedal) the guitar goes into the effect as always, so the pedal never
goes silent without the computer. The loop's channels are at unity gain whatever the computer's volume and mute.

## Using it with the TV box

`linux-gp150/usb-send-return` (outside this repository) is the Linux side: `usbsr --model amp.nam --card GP150 --in 7 --out 5,6`
captures recording 7 (the send; take 7 of the card's 8 channels) and plays the NAM's result on playback 5 / 6. (With the
original firmware the same program used `--in 2 --out 1,2`.)

## Full speed (a host without high speed)

A host that has only full speed (an ESP32-S3 as a USB host, for a Wi-Fi bridge) does not answer the controller's high-speed
chirp, and the controller comes up at full speed on its own. The usual configuration does not fit there (bulk of 512 bytes;
8 channels of 4 bytes at 48 kHz are over a full-speed frame's 1023), so when `usb_dcd_high_speed()` is 0 the device serves
`usb_desc_config_fs` (`src/usb/usb_desc.c`): interface 0 audio control (UAC 1 header, no units), interface 1 MIDI streaming,
bulk 0x03 / 0x83 of 64 bytes, 0x65 bytes in all. No audio then (an audio alternate is refused); the MIDI port, the Suite
protocol and the update work as always, and `usb_midi_start` opens the bulk endpoints at 64. At high speed nothing changes.
`emu_waveod.py` (`usb_full_speed`) checks the enumeration and that the protocol answers; **not tried on the pedal or with a
real S3** (the controller's fall back to full speed is the standard behaviour, not seen here).

## Not done / not verified

- On the pedal: the enumeration, the update over MIDI with the new descriptors, the audio, the latency, the load of the
  audio interrupt (the ISO ring is ~14 KB of the OCRAM, 3 KB are left) and the USB interrupt's priority over the audio one.
- No screen setting for the USB mode (a build constant); the Studio's setting does not reach this build.
- The loop's phase knob (the QME-200's USB Loop block has `Mix` and phase); the block here has `Mix` only.
- Going back: flash the base image with `tools/gp150/flash_pedal.py` as before (the bootloader's own USB is untouched).
