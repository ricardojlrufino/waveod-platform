"""Bring presets of the original GP-150 (.prst files, as the Valeton Suite exports them) into a pedal running waveod.

    .local/venv/bin/python tools/gp150/presets.py show FILES...
    .local/venv/bin/python tools/gp150/presets.py send FILES... [--at 5]

`show` prints what each file holds; it needs no pedal. `send` converts each file here to waveod's preset format
(waveod src/fw/wv_preset.h) and hands it to the pedal over its MIDI port, which saves it, OVERWRITING that preset.
A file named "NNN-..." goes to preset NNN (001 = 01 on the pedal); with --at the files go to that preset and the
following ones, in the order given. The file's state is all four scenes (A..D) of the preset.

A block whose effect waveod cannot run (a user IR, a capture of the NS) arrives switched off; `send` says which.
The effect library and the cabinet bank are read from --firmware.
"""
import argparse
import os
import re
import struct
import sys

from core import cab, flash, htfw, library                  # noqa: E402
import paths                                               # noqa: E402

SIZE, MAGIC, NONE = 1128, 0x04643011, 0x06000003
PRESETS = 240
BLOCKS = 'PRE WAH DRV NS AMP NR CAB EQ MOD DLY RVB VOL'.split()
GROUP, STORE = 0x5756, 0x0001
STATUS = {1: 'the pedal does not take this record', 2: 'the pedal could not write it (preset store in the flash)'}
MENU_NS, MENU_CAB, MENU_DRV = 3, 6, 2
FIRMWARE = paths.OFFICIAL
NAME, MAIN, SLOT, QUICK = 1, 3, 4, 5                        # chunks of the format


def label(n):
    return '%02d' % (n + 1)


def number(text):
    if not text.isdigit() or not 1 <= int(text) <= PRESETS:
        raise argparse.ArgumentTypeError('a preset is 1 .. %d, not %r' % (PRESETS, text))
    return int(text) - 1


def read(path):
    with open(path, 'rb') as f:
        d = f.read()
    if len(d) != SIZE or struct.unpack_from('<I', d)[0] != MAGIC:
        raise ValueError('not a GP-150 .prst (%d bytes)' % len(d))
    return d


def parse(d):
    """name, BPM, [(block, on, effect id)] in the order of the chain"""
    slots = [struct.unpack_from('<II', d, 0x84 + 0x44 * k) for k in range(12)]
    chain = [(BLOCKS[b], bool(slots[b][0]), slots[b][1]) for b in d[0x78:0x84] if b < 12]
    return d[0x2c:0x3c].split(b'\0')[0].decode('ascii', 'replace'), struct.unpack_from('<H', d, 0x24)[0], chain


def places(files, at=None):
    """the preset each file goes to: from --at on, or the number at the start of its name"""
    out = []
    for k, path in enumerate(files):
        if at is not None:
            n = at + k
        else:
            m = re.match(r'(\d+)', os.path.basename(path))
            if not m:
                raise ValueError('%s: no number in the name; say where with --at' % path)
            n = int(m[1]) - 1
        if not 0 <= n < PRESETS:
            raise ValueError('%s: there is no preset %d' % (path, n + 1))
        out.append(n)
    return out


class Library:
    """what waveod can run of the original's effects: {(block, id of a .prst): (index, id of a record)}"""

    def __init__(self, image):
        fw = htfw.Firmware(image)
        self.models = {}
        for block, menu in enumerate(library.Library(fw.data('d')).menus):
            if block in (MENU_NS, MENU_CAB):
                continue
            for e in menu:
                if e.name != 'None':
                    self.models[block, e.id] = (0, e.id)    # the pedal finds the model by its id
        bank = fw.data('e')                                 # a cabinet's record is its place in the bank
        for k in range(len(cab.factory(fw))):
            self.models[MENU_CAB, struct.unpack_from('<I', bank, cab.TABLE + cab.REC * k + 4)[0]] = (k, k)


def chunk(tag, data):
    return struct.pack('<BH', tag, len(data)) + data


def convert(prst, lib):
    """one .prst -> (the preset in waveod's format, the blocks that are on there but cannot run here)"""
    chain = list(prst[0x78:0x84])
    if sorted(chain) != list(range(12)):
        raise ValueError('not a chain of the 12 blocks: %s' % chain)
    name = bytes(c if 0x20 <= c < 0x7f else ord('?') for c in prst[0x2c:0x3c].split(b'\0')[0])
    slots, lost, selected = b'', [], None
    for block in chain:
        on, effect = struct.unpack_from('<II', prst, 0x84 + 0x44 * block)
        model = lib.models.get((block, effect))
        if model is None:                                   # no slot: the pedal leaves the block as it is, off
            if on and effect != NONE:
                lost.append(BLOCKS[block])
            continue
        knobs = prst[0x84 + 0x44 * block + 8:0x84 + 0x44 * (block + 1)]
        slots += chunk(SLOT, struct.pack('<BBbhIB', block, bool(on), block, *model, 15) + knobs)
        if on and selected is None:
            selected = block
    bpm = struct.unpack_from('<H', prst, 0x24)[0]
    main = struct.pack('<BbHBBB', prst[0x26], 0, bpm, 0, 0, len(chain)) + bytes(chain)
    quick = bytes([MENU_DRV if selected is None else selected] * 3 + [0, 1, 2])     # the home screen's knobs
    return b'WP\x01\0' + chunk(NAME, name) + chunk(MAIN, main) + slots + chunk(QUICK, quick), lost


def send(link, n, record):
    """one converted preset into preset n of the pedal"""
    body = struct.pack('<HHHHH', GROUP, STORE, STORE, 2, n)
    answer = link.transact('preset %s' % label(n), flash.message(body + record), STORE)[2]
    if answer[4]:
        raise RuntimeError(STATUS.get(answer[4], 'error %d' % answer[4]))


def effect_names(image):
    lib = library.Library(htfw.Firmware(open(image, 'rb').read()).data('d'))
    return {(k, e.id): e.name for k, menu in enumerate(lib.menus) for e in menu}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('action', choices=('show', 'send'))
    ap.add_argument('files', nargs='+')
    ap.add_argument('--at', type=number, help='first preset to write, as 5')
    ap.add_argument('--firmware', default=FIRMWARE, help='image with the effect library and the cabinets')
    a = ap.parse_args()
    data = [read(p) for p in a.files]
    if a.action == 'show':
        names = effect_names(a.firmware) if os.path.exists(a.firmware) else {}
        for path, d in zip(a.files, data):
            name, bpm, chain = parse(d)
            print('%s: "%s", %d BPM' % (os.path.basename(path), name, bpm))
            for block, on, effect in chain:
                if effect != NONE:
                    print('  %-3s %-3s %s' % (block, 'on' if on else 'off',
                                              names.get((BLOCKS.index(block), effect), 'id %#010x' % effect)))
        return 0
    where = places(a.files, a.at)
    if len(set(where)) != len(where):
        raise SystemExit('two files go to the same preset')
    with open(a.firmware, 'rb') as f:
        lib = Library(f.read())
    converted = [convert(d, lib) for d in data]             # all of them before the first write
    if flash.pedal_usb() != flash.PID_NORMAL or not flash.pedal_rawmidi():
        raise SystemExit('pedal not found (it must be running waveod, not the update mode)')
    link = flash.Link(flash.pedal_rawmidi())
    try:
        if not link.sync():
            raise SystemExit('the pedal does not answer')
        for path, n, (record, lost) in zip(a.files, where, converted):
            send(link, n, record)
            print('%s -> %s%s' % (os.path.basename(path), label(n),
                                  '  (off, no model here: %s)' % ', '.join(lost) if lost else ''))
    finally:
        link.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
