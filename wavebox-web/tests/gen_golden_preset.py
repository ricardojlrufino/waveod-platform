"""Reference cases for src/proto/wvpreset.ts, made with studio/waveod_studio/wvpreset.py: presets decoded and read, and edits
applied in sequence with the bytes each one gives. Run from wavebox-web: npm run golden"""
import json, math, os, struct, sys
sys.path.insert(0, os.path.join(os.environ.get('WAVEOD_DIR') or os.path.join(os.path.dirname(__file__), '..', '..', 'waveod'), 'studio'))
from waveod_studio import wvpreset as W


def chunk(tag, body):
    return struct.pack('<BH', tag, len(body)) + bytes(body)


def main_chunk(vol, pan, bpm, loop, grp, order):
    o = [x & 255 for x in order] + [255] * (12 - len(order))
    return chunk(W.MAIN, struct.pack('<BbHBBB', vol, pan, bpm, loop, grp, len(order)) + bytes(o))


def slot_chunk(slot, on, menu, index, id_, knobs):
    return chunk(W.SLOT, struct.pack('<BBbhIB', slot, on, menu, index, id_, len(knobs)) + struct.pack('<%df' % len(knobs), *knobs))


def scenes_chunk(active, scenes, params, count=None):
    b = bytes([active, len(scenes) if count is None else count])
    for mask, name in scenes:
        nb = name.encode('latin-1')
        b += struct.pack('<HB', mask, len(nb)) + nb
    b += bytes([len(params)])
    for slot, knob, vals in params:
        b += struct.pack('<BB%df' % len(vals), slot, knob, *vals)
    return chunk(W.SCENES, b)


def mod_rec(i, typ, shape, sync, rate, steps, phase, glide, sens, att, rel, tail):
    return struct.pack('<BBBBfBBBbHH', i, typ, shape, sync, rate, steps, phase, glide, sens, att, rel) + tail


steps = bytes(range(0, 100, 7))[:16].ljust(16, b'\0')
adsr = struct.pack('<HHBBbbbB6x', 300, 20, 80, 1, -50, 25, 100, 1)
adsr_odd = struct.pack('<HHBBbbbB6x', 100, 0, 200, 9, -128, 127, 5, 7)    # sustain over 100, trigger unknown, curves out of range
mods_blob = (mod_rec(0, 1, 2, 0, 2.5, 8, 10, 3, -4, 10, 200, steps) + mod_rec(1, 4, 0, 3, 0.5, 8, 0, 0, 0, 50, 400, adsr) +
             mod_rec(2, 3, 99, 1, 1.0, 16, 0, 0, 0, 5, 5, steps) + mod_rec(3, 4, 6, 0, 1.0, 8, 0, 0, 0, 1, 2, adsr_odd) +
             mod_rec(7, 1, 0, 0, 1.0, 8, 0, 0, 0, 1, 1, steps) + mod_rec(1, 9, 0, 0, 1.0, 8, 0, 0, 0, 1, 1, steps))

full = (b'WP' + bytes([1, 0]) + chunk(W.NAME, 'Clean ç'.encode('latin-1')) + chunk(W.STYLE, b'Rock') +
        main_chunk(60, -10, 128, 1, 2, [3, 0, 5, 1]) +
        slot_chunk(0, 1, 4, 3, 0x11223344, [0.5, 1.5, -2.0]) + slot_chunk(1, 0, 2, -1, 7, []) + slot_chunk(3, 1, 0, 9, 0xFFFFFFFF, [1.0]) +
        slot_chunk(5, 1, -1, 0, 0, [0.0]) +
        chunk(W.ROUTE, bytes([1, 1, 0, 0])) +
        scenes_chunk(1, [(0b100101, 'Intro'), (0b1011, 'Solo çé'), (0b1, ''), (0b11111, 'Four')], [(0, 1, [0.1, 0.2, 0.3, 0.4]), (3, 0, [1.0, 2.0, 3.0, 4.0])]) +
        chunk(W.MODS, mods_blob) + chunk(99, b'unknown\0') + chunk(W.CONTROLS, bytes(range(20))))

blobs = {
    'full': full,
    'empty': b'WP' + bytes([2, 5]),
    'no main': b'WP' + bytes([1, 0]) + chunk(W.NAME, b'x'),
    'short main': b'WP' + bytes([1, 0]) + chunk(W.MAIN, bytes(18)),
    'two scenes': b'WP' + bytes([1, 0]) + main_chunk(50, 0, 100, 0, 0, [0]) + slot_chunk(0, 1, 1, 0, 1, [1.0]) + slot_chunk(2, 0, 3, 0, 2, [2.0]) +
                  scenes_chunk(0, [(0b1, 'a'), (0b101, 'b')], []),
    'scenes cut': b'WP' + bytes([1, 0]) + slot_chunk(0, 1, 1, 0, 1, [1.0]) + chunk(W.SCENES, bytes([1, 3, 1, 0, 5, 65])),
    'scenes too short': b'WP' + bytes([1, 0]) + chunk(W.SCENES, bytes([1])),
    'scenes params cut': b'WP' + bytes([1, 0]) + slot_chunk(0, 1, 1, 0, 1, [1.0]) + chunk(W.SCENES, bytes([0, 1, 1, 0, 0, 2, 0, 1]) + struct.pack('<f', 1.0)),
    'active is the last scene': b'WP' + bytes([1, 0]) + slot_chunk(0, 1, 1, 0, 1, [1.0]) + slot_chunk(1, 0, 1, 0, 2, [1.0]) +
                                scenes_chunk(3, [(0b01, 'a'), (0b10, 'b'), (0b11, 'c'), (0b00, 'd')], []),
    'active over 4': b'WP' + bytes([1, 0]) + slot_chunk(0, 1, 1, 0, 1, [1.0]) + scenes_chunk(9, [(1, 'q')], []),
    'order has a hole': b'WP' + bytes([1, 0]) + main_chunk(50, 0, 100, 0, 0, [2, 7, 0]) + slot_chunk(0, 1, 1, 0, 1, [1.0]) + slot_chunk(2, 1, 1, 0, 2, []),
    'route dual': b'WP' + bytes([1, 0]) + chunk(W.ROUTE, bytes([0, 2])),
    'route unknown': b'WP' + bytes([1, 0]) + chunk(W.ROUTE, bytes([0, 9])),
    'slot short': b'WP' + bytes([1, 0]) + chunk(W.SLOT, bytes(9)),
    'slot cut knobs': b'WP' + bytes([1, 0]) + chunk(W.SLOT, struct.pack('<BBbhIB', 1, 1, 1, 0, 5, 9) + struct.pack('<2f', 1.0, 2.0)),
    'trailing bytes': b'WP' + bytes([1, 0]) + chunk(W.NAME, b'ab') + b'\x05\x01',
}
bad = {'not WP': b'XX\x01\x00', 'version 0': b'WP\x00\x00', 'too short': b'WP\x01', 'chunk cut': b'WP\x01\x00' + struct.pack('<BH', 1, 9) + b'abc'}


def round_trip(x):
    if isinstance(x, W.Slot):
        return dict(slot=x.slot, on=x.on, menu=x.menu, index=x.index, id=x.id, knobs=list(x.knobs))
    if isinstance(x, dict):
        return {str(k): round_trip(v) for k, v in x.items()}
    if isinstance(x, (list, tuple)):
        return [round_trip(v) for v in x]
    return x


def views(p):
    return dict(name=p.name, style=p.style, volume=p.volume, bpm=p.bpm, main=round_trip(p.main()), slots=round_trip(p.slots()),
                chain=round_trip(p.chain()), route=p.route_mode(), scenes=round_trip(p.scenes()), mods=round_trip(p.mods()),
                chunks=[[t, len(b)] for t, b in p.chunks], hex=p.encode().hex())


cases = []
for name, blob in blobs.items():
    p = W.Preset.decode(blob)
    cases.append(dict(name=name, hex=blob.hex(), views=views(p), reencoded=p.encode() == blob))
errors = []
for name, blob in bad.items():
    try:
        W.Preset.decode(blob)
        err = None
    except W.FormatError:
        err = 'FormatError'
    errors.append(dict(name=name, hex=blob.hex(), error=err))
assert all(e['error'] for e in errors)

# edits applied in order to the full preset (and to one with no main): the encoded bytes after each
def scenes_in(sc):
    return dict(active=sc['active'], params=sc['params'], scenes=[dict(name=s['name'], on={int(k): v for k, v in s['on'].items()}) for s in sc['scenes']])

mods_new = [dict(W.mod_default('lfo'), shape='saw down', rate=3.25, sync=2), dict(W.mod_default('off')),
            dict(W.mod_default('adsr'), decay=999, curve=[10, -10], trig='shot', retrig=1), dict(W.mod_default('seq'), step=[5, 6, 7])]
ops = [
    ['name', 'A very long preset name that does not fit'], ['name', 'Ünï ☃ 日本'], ['style', 'Heavy Metal Style'],
    ['volume', 72.5], ['volume', 73.5], ['volume', 150], ['volume', -3], ['volume', 0.5], ['volume', 1.5],
    ['scenes', {'active': 2, 'params': [{'slot': 1, 'knob': 2, 'values': [0.5, 1.0]}],
                'scenes': [{'name': 'Un', 'on': {'0': True, '1': False}}, {'name': 'Dos ç much too long', 'on': {'0': False, '1': True}}, {'name': '', 'on': {}}]}],
    ['mods', mods_new],
    ['mods', [W.mod_default('off')] * 4],
]
edits = []
for start in ('full', 'no main'):
    p = W.Preset.decode(blobs[start])
    steps_out = []
    for op in ops:
        k, arg = op
        try:
            if k == 'name': p.name = arg
            elif k == 'style': p.style = arg
            elif k == 'volume': p.volume = arg
            elif k == 'scenes': p.set_scenes(scenes_in(arg))
            elif k == 'mods': p.set_mods(arg)
            err = None
        except W.FormatError:
            err = 'FormatError'
        steps_out.append(dict(op=op, error=err, hex=p.encode().hex()))
    edits.append(dict(start=start, steps=steps_out, final=views(p)))

labels = [W.preset_label(i) for i in (0, 1, 3, 4, 59, 239)]
json.dump(dict(cases=cases, errors=errors, edits=edits, labels=labels), sys.stdout)
