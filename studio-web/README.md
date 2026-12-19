# waveod Studio Web

waveod Studio as a stand-alone web page: no Python, no pywebview. The page talks to the pedal or the wavebox itself, over

| Transport | Wire | Where |
|---|---|---|
| Web MIDI | USB MIDI SysEx | QME-200 and GP-150 on USB (Chrome, Edge, Opera) |
| Web Bluetooth | the editor's GATT channel, service `0809`, characteristic `af40` | GP-150 and the box, through the panel's Bluetooth |
| WebSocket | the same packets, one per binary message | `waveod-arm64` on the wavebox |

Two protocols run over them, one driver each, behind the `Backend` interface of `studio/ui/src/lib/api.ts`:

- **waveod's own, group `0xF`** (`src/editor/`): what Studio speaks today. SysEx framing in `src/proto/sysex.ts`.
- **the Valeton Suite's** (`src/board/gp150/suite.c`, `docs/gp150/suite_protocol.md`): what the GP-150 and the box answer.

## State

Phase 0: the transport interface and the three transports (`src/transport`), the SysEx framing and LZO1X (`src/proto/sysex.ts`,
`lzo.ts`), byte for byte as `studio/waveod_studio/usb/htmidi.py`.

Phase 1 (group 0xF, part one): `src/proto/link.ts` (the request / answer round trip: one request at a time, NAK, timeout, retries
for requests that change nothing) and `src/proto/pedal.ts`: info, flash status, meters, presets list, get / put / load / move / copy /
erase, the chain screen (rig, block, catalog, edit) and the GLOBAL settings. Answers keep `protocol.py`'s names.

`src/proto/wvpreset.ts` is the preset format (`wvpreset.py`): decode / encode with unknown chunks kept, name, style, volume, main,
slots, chain, route, scenes and modulators, read and written. `tests/gen_golden_preset.py` decodes 16 presets and applies the same
edits in Python and in TypeScript; the bytes after each edit are compared (`tests/preset.test.ts`).

`src/proto/controls.ts` is the control table (`controls.py`, without its Portuguese texts): the chunk's codec as the firmware reads it
(links it would drop are dropped), the queries (`of`, `group`, `runs`, `inherited`), the editing helpers (`own`, `add`, `remove`,
`set_param`, `set_midi`, `set_simple`) and describe's answer. `Pedal` gained `describe`, `global_controls` and `set_global_controls`.
`tests/gen_golden_controls.py` has 21 raw tables (13 of them with links the firmware drops), the queries, 23 edits and 7 describe answers.

`src/proto/favorites.ts` is the favorites' record and the `.wvfav` file (`favorites.py`), and `Pedal` has the protocol 17 calls: `favorites`,
`favorite_get`, `favorite_put`, `favorite_of`, `favorite_apply` and `apply_record` (the block clipboard). `tests/gen_golden_favorites.py`: 14
records encoded, 23 decoded (broken ones too), 22 files read. One difference from Python: `.wvfav` text is written with JSON.stringify,
so numbers like 1.0 come out as 1 (the same value).

`src/proto/wvlib.ts` is the effect library (`wvlib.py`): a module's descriptor read from its ELF, the library image parsed and packed
(CRC-32 included). `src/proto/irs.ts` reads the user IR and Clone file systems as the firmware lays them out, and packs / unpacks a
slot's samples. There is no ARM toolchain here, so `tests/media_fixtures.py` builds the module ELFs by hand (descriptor, parameters,
relocations) and both sides read them. `Pedal` now has the rest of the group: `clocks`, `lock_test`, `latency_result`,
`measure_latency`, `library_info`, `library`, `write_library`, `clone_names`, `clones`, `write_clone`, `clone_data`, `ir_names`,
`user_irs`, `write_ir`, `rename_ir`, `live`, `controls` (the remote controls), `screen`, `read_flash` and `dump`. The Link can send a
message with the data flag and wait for another command's answer (Clone and IR writes), or send one nobody answers (`rename_ir`).

`npm test` (253 tests) plays the pedal's answers, built field by field by `tests/gen_golden_pedal.py`, to both `protocol.py` and
the TypeScript, and compares the requests sent and what each returns (`npm run golden` makes the vectors again). It already
caught a wrong offset in the move / copy answer. The transports and the driver have not run against a pedal or the emulator
(no firmware is built here): that is the first thing to do with one.

Left of group 0xF: **drums** (`drums.py`, on purpose) and the conversions that make what the slots hold: WAV to a user IR (`irs.py`:
`read_wav`, `resample`, `convert`) and a `.nam` to a Clone capture (`nam.py`), which are step 5's. The Python texts of `Pedal`
(`status_text` of the latency test, the error messages) are English here.

The page-facing helpers that live in `webapp.py` (`table_view`, `table_from` with its checks, `mods_from`'s limits, the key and link
texts) are not ported yet: they belong to the `Backend` adapter (step 5).

## Next

2. Drums. A WebSocket bridge to the emulator (`tools/emu.py`) to test against the firmware itself.
3. The Suite driver: BLE / USB framing (7F crc total offset seq part, ACKs, repeats), the messages of `suite_protocol.md`.
4. The box's WebSocket server in `waveod-arm64` (it carries the Suite's packets; it needs the choice of port, who may connect,
   and no listening on the network without a switch).
5. Move the Svelte interface (`studio/ui`) here, its `Backend` implemented by the drivers; screens a protocol does not cover
   are hidden. File dialogs become `<input type=file>` and downloads; NAM and IR conversion (`nam.py`, `irs.py`, `pack.py`)
   move to TypeScript, or stay as pedal-side features.
6. Hosting: a static build, served by the box itself and by any HTTPS host (Web MIDI and Web Bluetooth need a secure context;
   a page on HTTPS cannot open `ws://` to a box, so the box serves the page or a `wss://`).

## Limits that decide things

- Web Bluetooth and Web MIDI exist in Chromium browsers only (Chrome, Edge, Opera, Android Chrome); not in Safari or Firefox.
  The WebSocket works everywhere.
- Python-only parts of Studio (firmware update through the bootloader, the reamp through the sound card, flash dumps
  larger than a transfer) have no web equivalent yet.

## The box (GP-150 engine)

The box's firmware answers the same group 0xF (the subset in `docs/wavebox/editor.md`: info, presets with move / copy / erase, describe, and the VFX effects, `vfx_slots`,
`vfx_about`, `vfx_write`, `vfx_reload`), over a WebSocket (`waveod-arm64 --ws 8765`). `info().engine` says `gp150` there. `npm test` compiles that
server with the engine stubbed (`tests/box/harness.c`) and runs the Pedal against it (`tests/box.e2e.test.ts`; skipped without `cc`).
