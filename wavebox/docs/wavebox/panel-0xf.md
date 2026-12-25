# Migrating the WT32 panel from the Suite to waveOD's group 0xF (plan)

Decided with the user (2026-12-19): only the panel's link **to the box** migrates; the panel's code for the real GP-150 (BLE, Suite,
menus) stays as it is. The box then drops the Suite on its side (`suite.c`, `bt_suite.c`, the panel's use of `bt_link_*`). Live edits use the
waveOD messages `rig / block / catalog / edit` (`0x1F000015..18`, `src/editor/wv_rig_msgs.c`). One delivery, but built in the order below.

## What the panel asks today (wavebox/panel/src/pedal.c) and where it goes

| Suite (now) | Group 0xF |
|---|---|
| `0x1010` names of presets | `0x1F000002` list (240) |
| `0x3011` read / choose a preset | `0x1F000003` get / `0x1F000005` load; the live state by `rig` |
| `0x3031` block on/off | `edit` EDIT_ON |
| `0x3032` another effect | `edit` EDIT_REPLACE (EDIT_PLACE for a free block) |
| `0x3033` a knob | `edit` EDIT_PARAM |
| `0x3034` order | `edit` EDIT_MOVE / EDIT_INSERT |
| `0x3090` routing (waveod's own) | `edit` EDIT_ROUTE, EDIT_JOINT, EDIT_PLACE, EDIT_REMOVE |
| `0x1020` save | `edit` EDIT_NAME then EDIT_SAVE |
| `0x3070` changed, pushes | `rig` dirty byte; the panel polls `rig` and acts when `gen` moves (0xF has no push) |
| `0x1000..1003` VFX | `0x1F000030..33` (done) |
| the catalog of effects (`catalog.c`) | `catalog` by menu and page; `block` for a block's parameters |

## Pieces

1. **Box, messages** (`src/engine/gp150/box_msgs.c`): `rig` (the fields the GP engine has: index, dirty, volume, tempo, route mode/split/merge,
   joints, order, per slot on/menu/index/id/cell/name/parameters; the QME-only parts (scenes, lanes) zero), `block`, `catalog`, `edit`.
   Each maps to `gp_app_remote_*` (`on`, `model`, `knob`, `order`, `route`, `add`, `save`); `gen` counts what changes the chain. Unit-test with
   the harness and `wavebox-web` (`Pedal.rig/block/catalog/edit`).
2. **Transport**: the panel's serial link (COBS, `platform/linux/link.c`, `bt_link_*`) carries the SysEx+LZO packets of `editor/link.c` instead of
   Suite parts. The panel firmware needs `editor/link.c` and `lzo.c` (portable C) in `platformio.ini`.
3. **Panel** (`wavebox/panel/src/pedal.c`, 1015 lines): a box transport beside the pedal's: the same `struct pedal` and `pedal_*` API, so the UI is untouched.
4. **Remove** the Suite on the box side once `tools/wavebox/panelcli.c` (the panel's `pedal.c` against wavebox-x32 over a pty) and the `*.test`
   scripts in `tools/wavebox` pass on 0xF. `vfx about` is `vfx_describe` (`engine/gp150/vfx.c`), shared by the Suite and `box_msgs.c`.

## Checks to pass
`panelcli` scripts (`tools/wavebox/panel.test`, `preset-switch.test`, `route.test`, `save.test`, `switch.test`, `blocks.test`, `vfx-arm64.test`), the C host suite,
`wavebox-web` and `waveod-gp150/tests/web` `npm test`, and the box under qemu with a real VFX. The panel on hardware is not tested.

## State (2026-12-19)

Done and run against wavebox under qemu (`tools/wavebox/test.sh [script]`): box `rig / block / catalog / edit` (catalog extended with each effect's
cost and parameters), the serial transport (SysEx in frames marked 0xF1, `platform/linux/link.c`, `midi_ws.c`), and the panel's `wavebox/panel/src/pedal_box.c`
(the same `pedal.h`; `pedal.c`, the Suite, is now only for the real pedal over BLE). `panelcli` passes `box-0xf.test`, `panel.test`, `route.test`,
`blocks.test`, `switch.test`, `preset-switch.test` and `save.test` (once in a run a save took longer than the script's 1.5 s). The VFX install
(info, write, reload) is written in `pedal_box.c` but only the reload was run: there is no container of the target here to install.
The armhf engine (`engine/gp150/fx.c`) has no catalog (`gp_fx_items` gives 0): the panel needs the arm64 engine. The panel on hardware is not tested.

Not done: removing the Suite from the box. `suite.c` and `bt_suite.c` are shared with the pedal firmware (the original's editor over USB / BLE) and
`vfx_describe` (the engine) serves `vfx about` for both, so they stay until that is decided.
