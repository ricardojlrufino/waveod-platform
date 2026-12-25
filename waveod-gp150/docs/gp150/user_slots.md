# User IRs and NAM captures

Sent from the computer over USB MIDI, with the pedal running waveod:

    .local/venv/bin/python tools/gp150/slots.py ir  1 cabinet.wav        # IR slots 1..20
    .local/venv/bin/python tools/gp150/slots.py nam 1 amp.nam            # NAM slots 1..20
    .local/venv/bin/python tools/gp150/slots.py list
    .local/venv/bin/python tools/gp150/slots.py del nam 1

- **IR:** WAV, any rate and depth; the first channel, brought to 48 kHz, 2048 samples, peak 1.0. Listed in CAB after the
  factory cabinets as `USER IR`, played by the factory's CAB IR module.
- **NAM:** A2-Lite models only. Listed as the models of the NS block (Gain, Volume, Bass, Middle, Treble). Runs at
  48 kHz without resampling; a model trained at 44.1 kHz plays about 9 % off. One NAM block at a time: a second one in
  the chain passes the signal through. SnapTone captures of the original are not read.
- Presets keep a slot's number, not its contents: replacing a slot changes what those presets play.

## Inside

Flash `0xeb0000`-`0xf28000` (`ui/gp150/gp_slots.h`): 40 slots of 3 sectors, the header written last. The NAM engine
(`board/gp150/nam.c`, `nam/a2.c`) lives in the memory windows of the factory's NS ClONE module, which waveod does not
load. Message `0x5756 0x0020` (`board/gp150/midi_in.c`).

## To check on the pedal

The sound and level of a capture, the DSP load with one (the block is counted as 40 %, not measured), and the sound of
a user IR.
