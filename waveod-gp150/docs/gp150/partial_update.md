# Partial firmware update

A full update over USB MIDI sends about 1960 blocks of 4 KB and takes about 5.5 minutes. The bootloader only writes
what it receives, so `flash_pedal.py` can send just the difference to the image already on the pedal.

```sh
$P -u tools/gp150/flash_pedal.py flash $L/images/waveod.bin --yes --enter --fast
$P -u tools/gp150/flash_pedal.py flash NEW.bin --yes --enter --previous OLD.bin
```

`--fast` compares with the last image this tool wrote (`.local/gp150/work/on-pedal.bin`); without that record it
sends everything.

## When not to use it

**The bootloader cannot say what is in the flash.** If anything else wrote to the pedal since (the manufacturer's
Suite, another computer, another tool), the record is wrong and the result is a mix of two images. Flash without
`--fast` then. To recover, enter update mode with the footswitches (A + B + PARA at power-on) and flash a whole image.

## What the update program accepts

From the disassembly of the bootloader (section start `0x6000bf98`, block `0x6000c008`, commands `0x6001197c`):

- **Section start (`0x0020`)**: only the id, flash address, length and block count are used. The CRC is not read.
- **Block (`0x0030`)**: sections `b`..`f` are written at once, at consecutive addresses; the block index is ignored and
  each 4 KB sector is erased on entry. `g` (Bluetooth) and `h` (power controller) are collected in RAM.
- **Finish (`0x0060`)**: Bluetooth and power controller are programmed only if `g` / `h` arrived. No check that every
  section came, and none of the order. No check of the address was seen either: the sender must refuse anything below
  `0x38000`.

So a "section" may start at any sector of `b`..`f` and hold only the changed blocks.

## The boot mark

The first word of the app (`0x38000`) is the mark the bootloader needs to start it; the update program writes it at the
end. **A partial update always sends the block at `0x38000` first**: that erases the mark, so an interrupted update
stays in update mode instead of starting a half-written app.

## Measured on a pedal (2026-12-24)

| Sent | Blocks | Total time |
|---|---|---|
| `b`..`f`, without `g` / `h` | 1801 | 259 s |
| one changed sector | 1 | 10 s |

Both with one menu label changed, checked on the screen. Of a block's 134 ms, about 72 ms is sending (2.1 ms per frame)
and 52 ms the pedal erasing and writing.
