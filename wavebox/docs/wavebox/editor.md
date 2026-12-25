# waveod's editor protocol on the box (wavebox, wavebox-x32)

The box runs the GP-150's engine and effects (`gp_app`, `chain_prog`, `vfx.c`), and the editor talks to it with waveod's own protocol,
the group 0xF of `src/editor/wv_msgs.c`, the one waveod Studio uses with the QME-200: SysEx packets with LZO payloads
(`editor/link.c`), presets in waveod's format (`fw/wv_preset.h`). No Valeton Suite frames are involved.

    page (wavebox-web) --WebSocket, one SysEx packet a message-->  net/ws.c --usb_midi_*--> editor/link.c
                                                                                               --> engine/gp150/box_msgs.c --> gp_app, vfx.c

`--ws [ADDR:]PORT [--ws-origin ORIGIN]` turns it on (off otherwise; the loopback if no ADDR). There is no password: for any other address give
`--ws-origin`, and only a page from that origin is let in. A page on HTTPS needs the browser's
permission for the local network, which it asks for.

## Messages

Those of `wv_msgs.c`, with the same bytes, that the engine can answer: `0x1F000001` info, `02` list, `03` get, `04` put, `05` load, `06` move,
`07` copy, `08` describe, `29` erase, and the live chain: `15` rig, `16` block, `17` catalog, `18` edit.

- **rig / block / catalog / edit** (`0x1F000015..18`) are those of `editor/wv_rig_msgs.c` on the GP engine: a slot is one of its 12 blocks,
  a cell one of its 12 places, a menu one of its 12 kinds, and a catalog item a model of it. There are no scenes, lanes or preset volume (told as
  nothing), and a parameter's default is not told by block (its minimum is sent). After its items, the catalog answer carries each one's cost and
  parameters, for the GP-150's panel.
- **move** shifts the places between `from` and `to` by one (records of the store, one by one; an empty place stays empty, a factory preset is
  stored where it lands), and the preset in play keeps being the same one, edits included. **copy** of the preset in play takes its edits.
- **erase** leaves nothing stored in the place: the first places show the factory's preset again, the others are empty.
- **describe** gives the control table of any preset. The blocks with the names and ranges of their parameters come for the preset in
  play (index = the active one, or 0xFFFF) from the loaded effects, and for a stored one from the installed effects, looked at without loading
  (`gp_fx_peek`: the model of the slot's menu with the slot's id, else the one at its index; a slot whose effect is not installed is left out).
  A build that cannot look (the pedal's `fx.c`) gives count 0 for a stored preset. Byte 11
of info says what answers: 0 the QME-200's engine, 1 the GP-150's. The rest of the group (the global controls, latency, flash, screen, Clone, drums, favorites, meters, `live`) is left unanswered (the page's request times
out) until the engine has something to say; the QME-200's library (`0D..0F`) does not exist here, the VFX replace it:

| cmd | request | answer |
|---|---|---|
| `0x1F000030` vfx info | | the specification's 0x1003: `u16 version, u16 abi, char target[16], u16 slots, u16 parts`, then 150 x 40 bytes (slot, state 0 whole / 1 empty / 2 part, room, id, block, part, parts, name) |
| `0x1F000031` vfx about | `u32 block, u32 index` | `u8 block, u8 flags (1 installed, 2 the whole catalogue), u16 index, u16 count, u16 0`, then the effect: `u32 id, u8 block, u8 cost, u8 knobs, u8 0, name\0, type\0`, per knob `name\0, f32 min, max, step, default, u8 position, unit, flags (1 synced, 2 hidden), division (0xFF none), 0, 0` |
| `0x1F000032` vfx write | `u32 slot (1..150), container` | `u32 slot, i32 status` (enum vfx_status: 0 stored, 1 no slot, 2 too large, 3 format, 4 CRC, 5 target, 6 block, 7 flash, 8 record) |
| `0x1F000033` vfx reload | | `u32 0, i32 0`; the effects written are then listed: on the box in place, the audio goes on (`a64_fx.c`: `fx_reload`), an effect installed again with another content replaces the one listed in the blocks that run it (docs/wavebox/vfx.md) |

A container is at most 7980 bytes; a larger effect goes in parts, one a slot, as the specification has it (`vfx_write` takes the part's header).
Not there yet: removing an effect.

## wavebox-web

`Pedal` (src/proto/pedal.ts): `info().engine`, `vfx_slots()`, `vfx_about(block, index)`, `vfx_write(slot, container)`, `vfx_reload()`.

## Tests

- `tests/web/box.e2e.test.ts` (of `waveod-gp150/`): compiles the firmware's server (`box_msgs.c`, `editor/link.c`, `lzo.c`, `ws.c`) with the engine stubbed
  (`tests/web/box/harness.c`), and plays it with the Pedal over a real WebSocket. It found two defects of `ws.c` on its way (a full queue dropping the
  link, a frame unmasked twice).
- By hand, 2026-12-19: `wavebox` (`tools/wavebox/arm64/build-box.sh`) under `qemu-aarch64-static`, `--card none`: info, the 240 presets, get / put /
  load, copy, move (114 ms for 4 places, the active preset follows), erase, describe's table, the slots of the target `vfx-arm64`. Then, with a real effect
  of `UnpackedEffects/CONVERTE_VFX` (`05_01.vfx`, the container of its gp150 build, installed by `vfx_write` + `vfx_reload`: listed as slot 1,
  id 27, block 0, "Gate 1"): describe of a stored preset named it with its parameter (Threshold 0..100, step 1) by menu and index, by id with a
  wrong index, and left it out for an id that is not installed. Larger effects (over 7980 bytes) were not tried: they go in parts. Nothing ran on a box.

## What is left of the Suite

`bt_suite.c`, `suite.c` and the panel's serial link (`platform/linux/link.c`, now `panel_open` / `panel_poll`) are as they were: the WT32
panel (`wt32-sc01-waveod`) still speaks the Suite to the box and has to move to this protocol before they can go.
