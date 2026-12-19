# Installed effects (VFX) on the GP-150

waveOD takes the effects of the [VFX specification](https://github.com/ricardojlrufino/vfx-guitar-plugin-spec) (container 5,
target `gp150`, ABI 1) with the same four MIDI commands as the original's VFX firmware, so the same tools install them:
fx-studio in the browser, or the specification's `tools/upload.py`.

## Use

1. Send a `.vfx` to a slot (1 to 150) over USB. An effect larger than a slot (7980 bytes) goes in up to 8 parts, one a slot,
   32000 bytes in all: the tools do it.
2. Restart the pedal (the tools ask for it with `0x1002`). Unsaved changes to the preset are lost.
3. The effect is in its block's list with the factory's, after those of the same type. Presets keep its identifier; without
   the effect the block comes up with the first model of its menu.

**The pedal hangs because of an effect:** turn it on with **BACK** held. The installed effects are then left out, and the
slot can be written again. An effect is native code with nothing around it, and the slots outlive a firmware update.

Not there: removing an effect (the specification has no command; write another one over it).

Over Bluetooth the same commands install too: a container takes up to 67 packets, put together by `bt_suite.c` in any order;
the sender repeats the message with the same number until its ACK, and each round fills in what the others missed. The
controller `wt32-sc01-waveod` installs this way.

## Where things are

| What | Where |
|---|---|
| Slots | flash `0xd80000`–`0xeac000`, 8 KB each, after the preset store. The original leaves it erased; its own NAM and SnapTone slots are not touched, nor read |
| Copies | SDRAM `0x80200000`, made at start-up (`vfx_init`); nothing plays from the slots |
| Code | `src/engine/gp150/vfx.c` (slots), `suite.c` (commands), `fx.c` (lists, loading) |

A write erases the slot, then programs the first page last: cut by the power, it leaves an empty slot. Containers are checked when
written and again at start-up; beyond the specification, waveOD checks that the record can be loaded and shown (sizes, entry
points, texts, knobs), with status 8 if not. An effect with the identifier of a factory one of its block is not listed.

`0x1001` lists a block's effects with the factory's first and the installed ones last.

## Two of the same block

The modules are linked for their block's memory. The second one of a block is moved (`reloc.c`), and compiled effects broke the
first version of that: an instruction such as `strd r0, r0, [r2, #12]` is the word `0x0003e9c2`, an address in PRE's window. The
code is now followed from Init and Process, and what is an instruction is never taken for an address.

## Checks

```sh
P=.local/venv/bin/python
build/host/waveod-tests                                   # tests/test_vfx.c: slots, parts, refusals, power cuts
$P tools/gp150/check_reloc.py 4 EFFECT.vfx ...            # moved effects play the same, bit by bit
$P tools/gp150/emu_vfx.py IMAGE.bin ELF EFFECT.vfx ...    # the whole firmware: installed over USB, restarted, played
```

With the 31 `gp150` effects of `tonefx-vfx-oss-effects`, 2026-12-15: all install, are described and play as on their own, twice in a
chain too. In emulation.

On the pedal, 2026-12-16 (`waveod-vfx-2`): an effect of the marketplace sent over Bluetooth by `wt32-sc01-waveod` was written in
about 5 s, and the pedal restarted when asked. How it sounds there was not recorded.

Across a restart the Bluetooth module keeps the BLE connection, and waveod comes back not knowing of it and does not answer: the
other side has to connect again.
