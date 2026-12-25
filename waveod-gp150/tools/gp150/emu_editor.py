"""The web editor's protocol (waveOD's group 0xF, engine/gp150/box_msgs.c) on the packed firmware in the emulator, over its USB
MIDI port, with waveod Studio's own client (waveod/studio/waveod_studio/protocol.py) and, at the end, the VFX specification's commands on
the same port.

    python emu_editor.py IMAGE.bin ELF
"""
import os
import random
import struct
import sys
import zlib

import paths  # noqa: E402  (same folder)

sys.path.insert(0, os.path.join(paths.WAVEOD, 'studio'))

from waveod_studio import irs, nam, protocol  # noqa: E402
from waveod_studio.usb import htmidi  # noqa: E402

from emu_vfx import READ, Computer, boot  # noqa: E402
from emu_waveod import Pedal, symbols  # noqa: E402

PARAM, ON, PLACE, MOVE, REMOVE, REPLACE, NAME, SAVE = 0, 1, 2, 3, 4, 5, 17, 11


class Port:
    """the client's transport over the emulated USB: the pedal runs while the client waits"""

    def __init__(self, pc):
        self.pc = pc

    def send(self, sysex):
        self.pc.host.send(bytes(sysex))

    def receive(self):
        self.pc.p.run(20, self.pc.sym)
        self.pc.host.receive()
        out, rx = [], self.pc.host.rx
        while 0xf7 in rx:
            end = rx.index(0xf7) + 1
            out.append(bytes(rx[:end]))
            del rx[:end]
        return out


def main(image_path, elf):
    with open(image_path, 'rb') as f:
        image = f.read()
    sym = symbols(elf)
    failures = []

    def check(name, ok, detail=''):
        print('%-4s %s %s' % ('ok' if ok else 'FAIL', name, detail), flush=True)
        if not ok:
            failures.append(name)

    def connect(p):
        pc = Computer(p, sym)
        return pc, protocol.Pedal(transport=Port(pc), timeout=240.0)

    p = boot(image, sym)
    pc, pedal = connect(p)

    info = pedal.request(protocol.INFO)
    check('info: waveod, the GP-150 engine', info[:4] == b'WVOD' and info[11] == 1, repr(info[:12]))
    presets = pedal.presets()
    check('the 240 presets, the first active', len(presets) == 240 and presets[0]['active'], repr(presets[0]))

    rig = pedal.rig()
    check('the chain of the preset in use', len(rig['blocks']) >= 8 and rig['name'] == presets[0]['name'],
          '(%d blocks, %r)' % (len(rig['blocks']), rig['name']))

    catalogs = {m: pedal.catalog(m) for m in range(12)}
    sizes = [len(catalogs[m]) for m in range(12)]
    nmodels = list(p.uc.mem_read(sym['nmodels'], 12))
    check('the catalogue lists every model of every menu', sizes == nmodels, str(sizes))
    check('  with names', all(i['name'] for items in catalogs.values() for i in items))

    block = rig['blocks'][2]
    slot = block['slot']
    params = pedal.block(slot)
    check('the parameters of a block', params and all(q['name'] and q['min'] <= q['value'] <= q['max'] for q in params),
          '(%s: %s)' % (block['name'], [(q['name'], q['text']) for q in params]))

    q = params[0]
    new = q['min'] if q['value'] != q['min'] else q['max']
    got = pedal.edit(PARAM, slot, q['k'], 0, new)
    check('a value changed', got['result'] == 0 and pedal.block(slot)[0]['value'] == new, '(%s -> %s)' % (q['value'], new))
    check('  and the preset is marked as changed', pedal.rig()['dirty'])

    on = block['on']
    pedal.edit(ON, slot, int(not on))
    after = next(b for b in pedal.rig()['blocks'] if b['slot'] == slot)
    check('a block switched', after['on'] != on)

    menu = block['menu']
    other = next(i for i in catalogs[menu] if i['index'] != block['index'])
    got = pedal.edit(REPLACE, slot, menu, other['index'])
    after = next(b for b in pedal.rig()['blocks'] if b['slot'] == slot)
    check('another model in the block', got['result'] == 0 and after['name'] == other['name'],
          '(%s -> %s)' % (block['name'], after['name']))

    pedal.edit(10, 137)                                     # EDIT.BPM
    check('the BPM of the preset', struct.unpack_from('<H', pedal.request(protocol.RIG), 12)[0] == 137)
    got = pedal.edit(9, 33)                                 # EDIT.VOLUME: the VOL block's
    check('its volume', got['result'] == 0 and pedal.request(protocol.RIG)[11] == 33, str(got))
    pedal.edit(8, 2)
    check('another scene, told by the chain', pedal.rig()['scene']['active'] == 2)
    pedal.edit(8, 0)

    count = len(pedal.rig()['blocks'])
    pedal.edit(REMOVE, slot)
    check('a block taken out', len(pedal.rig()['blocks']) == count - 1)
    cell = block['cell']
    got = pedal.edit(PLACE, cell, menu, other['index'])
    after = pedal.rig()
    check('  and one put back in its place', got['result'] >= 0 and len(after['blocks']) == count
          and any(b['cell'] == cell and b['name'] == other['name'] for b in after['blocks']), str(got))

    pedal.edit(NAME, text='From the web')
    got = pedal.edit(SAVE, 9)
    check('saved as preset 10', got['result'] == 0 and pedal.presets()[9]['name'] == 'From the web', str(got))
    origin, record = pedal.get(9)
    check('  read back in waveod\'s format', record[:2] == b'WP' and b'From the web' in record, '(%d bytes)' % len(record))
    pedal.put(20, record)
    check('put into another place', pedal.presets()[20]['name'] == 'From the web' and pedal.get(20)[1] == record)
    pedal.copy(20, 30)
    pedal.erase(20)
    names = [e['name'] for e in pedal.presets()]
    check('copied and erased', names[30] == 'From the web' and names[20] != 'From the web')
    pedal.load(30)
    check('another preset chosen', pedal.rig()['index'] == 30 and pedal.rig()['name'] == 'From the web')
    desc = pedal.request(protocol.DESCRIBE, struct.pack('<I', 9))
    check('a stored preset described, its effects not loaded', struct.unpack_from('<Ii', desc)[0] == 9 and len(desc) > 100,
          '(%d bytes)' % len(desc))

    ir = irs.pack([0.5 if i == 0 else (i % 100) / 400 for i in range(irs.SAMPLES_48)])
    check('the user IR slots, empty', pedal.ir_names()[2] == 'User IR 3' and pedal.user_irs() == [None] * irs.SLOTS)
    pedal.write_ir(2, 'My cab', ir)
    got = pedal.user_irs()
    check('a 48 kHz IR written and read back', got[2] == dict(name='My cab', data=ir) and pedal.ir_names()[2] == 'My cab')
    check('  and listed as a cabinet', any(i['name'] == 'My cab' for i in pedal.catalog(6)))
    pedal.rename_ir(2, 'Other cab')
    p.run(500, sym)
    check('  and renamed', pedal.user_irs()[2] == dict(name='Other cab', data=ir))
    try:
        pedal.write_ir(3, 'short', irs.pack([0.1] * irs.SAMPLES))
        refused = False
    except protocol.PedalError:
        refused = True
    check('a 44.1 kHz one refused', refused)

    rng = random.Random(1)
    weights = struct.pack('<%df' % nam.NUM_WEIGHTS, *(rng.uniform(-0.1, 0.1) for _ in range(nam.NUM_WEIGHTS)))
    capture = struct.pack('<IHHffII', nam.MAGIC, nam.VERSION, nam.NUM_WEIGHTS, -18.0, 48000.0, zlib.crc32(weights),
                          0).ljust(nam.HEADER, b'\0') + weights
    pedal.write_clone(1, 'My amp', capture)
    got = pedal.clones()
    check('a NAM capture written and listed', len(got) == 20 and got[1]['name'] == 'My amp'
          and got[1]['kind'] == protocol.CLONE_NAM_48K and got[0]['kind'] == protocol.CLONE_EMPTY, str(got[1]))

    spec = pc.ask(READ, 0x1003, wait=3000)
    check('the VFX specification still answers on the same port (0x1003)', spec is not None and len(spec) == 24 + 40 * 150)
    check('  and the editor after it', pedal.request(protocol.INFO)[:4] == b'WVOD')

    check('the pedal did not restart nor fault', not p.reset)

    again = Pedal(image, store=p.store())           # turned off and on: what was saved stays
    again.audio = False
    again.replace_clocks(sym)
    again.run(1500, sym)
    pc, pedal = connect(again)
    check('the preset is there after a restart', pedal.presets()[30]['name'] == 'From the web')
    print('%d failures' % len(failures))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main(*sys.argv[1:3]))
