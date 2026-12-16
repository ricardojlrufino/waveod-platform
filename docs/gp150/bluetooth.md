# GP-150: how the app talks to the Bluetooth module (2026-12-12)

Stage 7 of the [plan](interface_plan.md). Read from the V1.1.1 app (disassembly, boot trace and **the app itself running
in the emulator with a simulated module**). **[P]** proven in the binary or in emulation; **[I]** inferred; **[D]**
unknown.

> Correction: an earlier study put the radio on LPUART5. **Wrong**: LPUART5 talks to the power controller (PD /
> charger); packets 0x80–0x8C set 4200 mV, 3500 mV and the USB VID/PID **[P]**. **The own firmware must not send those
> packets.**

## Connection

The JieLi SoC (section `g` of the update) talks to the RT1062 over **SPI**: LPSPI1, **the RT1062 is the slave**
(`CFGR1 = 0`), `TCR = 0xC0000007` (CPOL 1, CPHA 1, 8 bits, MSB first) **[P]**.

| Signal | Pin | Direction | Use |
|---|---|---|---|
| SCK, PCS0, SDO, SDI | `GPIO_SD_B0_00..03` (mux 4, pad `0x1B0B0`) | — | LPSPI1 **[P]** |
| GPIO2.8 | `GPIO_B0_08` | out | the processor is ready to talk **[I]** |
| GPIO2.9 | `GPIO_B0_09` | out | transfer armed: the module may clock **[I]** |
| GPIO1.10 | `GPIO_AD_B0_10` (pull-up) | in | low = the module wants to send **[P in code]** |
| GPIO1.11 | `GPIO_AD_B0_11` | in | read at `0xCB48`; function **[D]** |

Each transfer is **172 bytes**, half duplex: `u16 length` + up to 170 bytes **[P]**. Main loop routine (`0x5D28`)
**[P]**: if the receive buffer is free, GPIO2.8 = 1; with GPIO1.10 high and something to send, arm the send; with
GPIO1.10 low, arm the reception; in both cases GPIO2.9 = 1. When done (`0x5DE0`): after a send GPIO2.9 = 0; after a
reception GPIO2.9 = 0 and GPIO2.8 = 0.

## Link layer

```
data:  7F  crc7  total(2)  offset(2)  id  seq  body...
ACK:   7F  crc7  00 00     00 00      id  00
body:  [flags=1]  [crc8 of the data]  [length u16]  data
```

- `crc8`: polynomial `0x31`, MSB first, initial 0 (table at `0x33180`). `crc7` = `crc8(frame[2:]) & 0x7F` **[P]**.
- 2-byte header fields are in 7 bits: `low = v & 0x7F`, `high = v >> 7`. `total` = body length; `total` zero marks a
  control frame, its type in byte 4 (0 = ACK) **[P]**.
- `id` from 1 to 127, one per message; `seq` = 1 in single-fragment messages **[P]**.
- Each side acknowledges the other's data frames with the ACK of the same `id` **[P]** (the module's: **[I]**, by
  symmetry). Without an ACK the original app waits about 12 s before sending the next one.
- There is fragmentation (controls 3 and 4) and start / negotiation (1 and 2); none showed up with the short Bluetooth
  messages.

## Messages

`[type] [service] [command u16] data`. Type in bits 0–1: 1 = request or notice, 2 = reply; bit 3 = wants a reply.
Service 1 = Bluetooth **[P]**.

**What the module sends, read on the pedal (2026-12-12) [P]:** the state notices have **type 0** (`00 01 03 00 01 00` =
classic on; `00 01 06 00 01 00` = BLE), not 1. To each command it sends, besides the ACK, a reply `08 01 <cmd>` with no
argument (bit 3 = reply; bit 2 would be an error). The firmware from `s10` to `s12` accepted only type 1: the radio came
on and the sign stayed grey. The type had been assumed in the simulated module, so the checks passed.

| Command | Direction | Data | What |
|---|---|---|---|
| `0x01` | processor → module | 1 byte | classic Bluetooth (audio) on/off **[P]** |
| `0x07` | processor → module | 1 byte | BLE on/off **[P]** |
| `0x0E` | processor → module | — | at boot; probably a version request **[I]** |
| `0x02`, `0x08` | processor → module | name | audio name and BLE name (from renaming in the editor) **[I]** |
| `0x03` | module → processor | 1 byte | classic Bluetooth state **[P]** |
| `0x06` | module → processor | 1 byte | BLE server state **[P]** |
| `0x0B` | module → processor | 1 byte | BLE client state (connected) **[P]** |

**The button's rule** **[P]**: the BT key (bit 1) only inverts the wanted state (`0x2025CB56`). While the state reported
by the module differs from it, the app repeats command `0x01` (classic) and/or `0x07` (BLE) with the wanted value every
~500 ms. The states are at `0x2025CF84` (classic, BLE, client).

Captured from the original when BT is pressed (frame without the 2 length bytes):
`7f 6a 0a 00 00 00 01 01 | 01 eb 06 00 | 01 01 01 00 01 00`.

Other services seen in the dispatcher (`0x80016290`): 5 (blocks with a position, **[D]**) and **4, a byte stream**:
data `u32 length` + bytes, where the command says which GATT characteristic it is **[P on the pedal, 2026-12-15]**:

| Command | Direction | Characteristic | Bytes |
|---|---|---|---|
| `0x01` | module → processor (type 0) | `af40` (service `0809`), written | the editor's packet, as written |
| `0x01` | processor → module (type 0) | `af40`, notified | the editor's packet, 128 bytes at most **[P in emulation]** |
| `0x02` | module → processor (type 0) | BLE-MIDI (`7772e5db-…`), written | MIDI, without the BLE-MIDI envelope |

The editor's packets: [suite_protocol.md](suite_protocol.md).

## In the own firmware (2026-12-12, image `waveod-s13`)

- `src/board/gp150/bt_link.c`: frames, messages, ACK and the button's rule (C only, no hardware); `bt.c`: LPSPI1 slave
  by eDMA (channels 4 and 5, interrupt on channel 4), GPIO2.8 / 2.9 / 1.10, every 10 ms in the loop.
- The BT key turns it on and off (classic and BLE together); saved with the settings. The sign takes the right corner
  of the bar (home and editor), where the save button was: dim = off, grey = requested, blue = on (the module confirmed),
  green = a phone or computer connected. No focus.
- Only what was seen in the original: service 1, commands `0x01`, `0x07` and the boot's `0x0E`. No fragmentation and
  **nothing for the power controller**.
- MIDI over BLE, receive only (2026-12-15): control changes of service 4, command `0x02`, on any channel. CC 43..54 turn
  the 1st..12th block of the chain off (< 64) / on, as in waveOD (`gp_app_cc`). **Read on the pedal [P]:** the module
  passes on plain control changes, not only SysEx, without the BLE-MIDI envelope, as a notice of type 0:
  `00 04 02 00 | 03 00 00 00 | b0 2c 7f`.
- `gpio_write` now uses `DR_SET` / `DR_CLEAR` (the Bluetooth interrupt also writes GPIO2).
- **Checks:** `tests/test_bt.c` (frames come out byte for byte as the original's; cut frames and noise change nothing)
  and `tools/gp150/emu_waveod.py` (`bluetooth()`: simulated module as SPI master).
- **On the pedal (2026-12-12):** SPI works both ways (0 transfers abandoned in 1240), the module turns classic and BLE on
  and off and reports the state; `GP-150 BLE` shows in the PC scan with the MIDI-over-BLE service (`03B80E5A-…`), with a
  new random address at each start. Fixed in `s13`.
- **Seen by the owner (2026-12-12):** the sign turned blue on `s13`.
- **To check on the pedal:** that turning it off clears it, that `GP-150 Audio` shows on the phone, that the phone's
  audio comes out of the headphones, that the sign turns green on connection, that the state comes back after a restart,
  and that the guitar audio stays free of clicks with BT on.

## Where the audio comes in (2026-12-13)

On `s13` the phone connected to `GP-150 Audio` and **no sound came out** (owner). The radio was not the problem: the own
firmware dropped the inputs. Each SAI1 RX frame has 6 words; 0 and 3 are the guitar, and **1/4 and 2/5 are two stereo
pairs (left/right) that the original adds to the output** after the effects (`0x1eb14`), each with a gain:

| Pair | Gain to the output | Comes from | Gain to the USB recording |
|---|---|---|---|
| 1 / 4 | `0x20258034+0x1C`: setting `+0x9D` (0..100) | `0x1e2e8` | `+0x20`: dB in setting `+0x22` |
| 2 / 5 | `0x20258034+0x24`: setting `+0x1F` (0..100), with setting `+0x1E` | `0x1e396` | `+0x28`: dB in setting `+0x24` |

Global settings at `0x2025AB34` **[P in code]**. Which pair is Bluetooth and which is AUX **[D]**: `s14` adds both, with
gain 1 (before VOL), and neither an effect change nor the tuner mutes them. **[P in the emulator]**. A volume setting for
each input is still missing (in GLOBAL).

## Connected and LED (2026-12-13)

On `s14` the audio came out of the pedal (owner), but the sign stayed blue. Read on the pedal with `peek.py`: with the
phone, the module sends the classic state (`0x03`) as **1, then 3, then 7** **[P]**; they are levels, not on/off. The
original's rule (`0x2d850`) **[P in code]**, adopted in `s15`:

| State | BT LED (`GPIO2.15`, high = lit) | Sign |
|---|---|---|
| classic 1 or BLE 1–2 | blinks, 500 ms / 500 ms | blue |
| classic ≥ 2 or BLE ≥ 4 (or BLE client, `0x0B`) | lit | green |
| off | dark | dim |

**On the pedal (2026-12-13, `s15`, seen by the owner):** the phone's audio comes out of the headphones, the sign turns
green and the BT LED lights on connection. Not reported: blinking while waiting, clearing when turned off, noise, volume
relative to the guitar.

## Debugging on the pedal (temporary)

`tools/gp150/peek.py` reads and writes the own firmware's memory over USB MIDI (`midi_in.c`, group 0x5756, commands 0x10
and 0x11); `bt.c` counts transfers in `bt_count` and keeps the module's last 8 frames in `bt_log`. Example:
`python tools/gp150/peek.py <elf> bt_count link bt_log` (the ELF of the firmware that is on the pedal). **Reading a
reserved address or an unclocked peripheral crashes the firmware** (the pedal comes back in update mode, `84ef:0187`;
`tools/gp150/flash_pedal.py` recovers it). Remove before any release to others.

## Still unknown

1. Which input pair (1/4 or 2/5) is Bluetooth.

## How to reproduce

The module is simulated by writing to the receive buffer (`0x20201F10`: `u16` + frame, then clear `+0xB0`) and reading
what the app hands to the transmission at hook `0x5CE4`, on `UiEmu` (`tools/gp150/core/uiemu.py`). Addresses of app
V1.1.1: SPI state `0x5D28` / `0x5DE0`, message send `0x2D8E`, parser `0x80016290`, link `0x1CAD2`–`0x1DB54`.
