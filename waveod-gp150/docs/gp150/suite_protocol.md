# The original's editor protocol in waveod

waveod answers the protocol of the Valeton Suite, over USB MIDI and over BLE, so that an editor made for the original
GP-150 can drive it. `src/board/gp150/suite.c` holds the messages, without transport; `midi_in.c` (USB) and
`bt_suite.c` (BLE) carry them; `gp_app_remote_*` in `gp_app.c` do what is asked, under the rules of the controls.

## Transport

| | USB MIDI | BLE (service `0809`, characteristic `af40`) |
|---|---|---|
| Frame | `F0 7F crc total(2) offset(2) seq part` data as nibbles `F7` | `7F crc total(2) offset(2) seq part` data |
| Data in a part | 119 bytes | 120 bytes |

`total` and `offset` are 14 bits in two 7-bit bytes, `crc` is CRC-8 (0x31) & 0x7F of what follows it. Each request gets an
ACK (no data, the same `seq`); answers are objects cut in parts, all with the pedal's `seq`.

## Messages

`01 crc8 len(2) op class tag(2) tag(2) size(2)` then the data; `op` 0 writes, 3 reads or reports.

| Tag | From the editor | From the pedal |
|---|---|---|
| `0x1070` | query | `01 00 00 00`, as the original |
| `0x1010` | query | the names of presets 1..200 |
| `0x3011` | `u16 preset (FFFF: the one in use), 1` = read; `.., 0` = choose | the whole preset (1136 bytes); on its own when the preset changes |
| `0x3031` | `menu, on` | a block went on or off |
| `0x3032` | `u32 effect, menu` | another effect in a block |
| `0x3033` | `u32 effect (big endian), float, menu, parameter` | a value changed (the effect little endian) |
| `0x3034` | the 12 menus in order | the chain in another order |
| `0x1020` | `u32 preset, name[16]` = save | the same, once written |
| `0x3070` | query | 1 = something to save; on its own when it changes |

Changes are told once somebody has sent a request, until USB or BLE goes away (USB: also when nobody reads for 1 s). What
the editor itself asked for is not repeated, unless the pedal did otherwise: a block refused for lack of DSP, a value out of
its range, an effect waveod does not have.

## Where waveod differs from the original

- A read of the preset in use gives what plays, edits included; the original gives what is stored.
- Blocks are known by menu: of a menu repeated in the chain the editor sees and changes the first. One that is not in the
  chain shows as "None", off, after the others; choosing an effect for it adds the block. "None" for a block that is there
  turns it off.
- The scene in use is the one seen and edited. The editor sees 200 of the 240 presets.
- N->S has no effects here: choosing one is refused.
- Not answered (only acknowledged): `0x2000` (settings), `0x1080`, `0x1042` (user IRs), `0x1052` (N->S captures). The Suite
  asks for them on connecting; whether it goes on without them is not known **[D]**.
- An object is not sent again when the editor does not acknowledge it.

## Checks

`tests/test_bt.c` (the BLE channel, with bytes of the pedal's module and of the original app), `suite()` and `bluetooth()`
in `tools/gp150/emu_waveod.py`. **On the pedal (2026-12-15):** the list and the preset in use read whole
over USB. Over BLE parts were missing: the module leaves some frames without its ACK, though the SPI transfer ends well.
They are now sent again (`BT_RESEND_MS`); on the pedal, 15 of 15 presets and 5 of 5 lists arrived whole after it.

The tags `0x1000` to `0x1003` are the VFX specification's: [vfx.md](vfx.md).
