"""Reference cases for src/proto/controls.ts, made with studio/waveod_studio/controls.py: control tables decoded (the links the
firmware would drop included), queried, edited, and describe's answers. Run from wavebox-web: npm run golden"""
import json, math, os, struct, sys
sys.path.insert(0, os.path.join(os.environ.get('WAVEOD_DIR') or os.path.join(os.path.dirname(__file__), '..', '..', 'waveod'), 'studio'))
from waveod_studio import controls as C
from waveod_studio import wvpreset as W


def lk(key, modes, when, action, slot, arg, curve=None, flags=0, off=None, on=None):
    """a link as the chunk holds it: the optional parts only when its key and action have them"""
    b = struct.pack('<BBBBbB', key, modes, when, action, slot, arg)
    if C.sweeps(key) or action == C.MIDI:
        b += bytes([curve or 0, flags])
    if action in (C.PARAM, C.MIDI):
        b += struct.pack('<ff', off or 0.0, on or 0.0)
    return b


def tail(labels=None, colours=None, keymode=None, scene=None):
    out = b''
    for k in range(6):
        name = (labels or [''] * 6)[k].encode('latin-1')
        out += bytes([(colours or [0] * 6)[k], len(name)]) + name
    if keymode is not None:
        out += bytes(keymode)
    if scene is not None:
        out += bytes(scene)
    return out


def body(links, t=None):
    return bytes([len(links)]) + b''.join(links) + (t if t is not None else tail())


def link_view(l):
    return {k: getattr(l, k) for k in C.Link.__slots__}


def view(t):
    if t is None:
        return None
    return dict(links=[link_view(l) for l in t.links], colour=list(t.colour), label=list(t.label), keymode=list(t.keymode), scene_colour=list(t.scene_colour),
                hex=t.encode().hex())


valid = [
    lk(C.A, C.STOMP, C.PRESS, C.FN, -1, 8), lk(C.B, C.PRESET | C.STOMP, C.HOLD, C.BLOCK, 2, 1),
    lk(C.C, C.ALL, C.PRESS, C.PARAM, 1, 3, off=0.25, on=0.75), lk(C.D, C.SCENE, C.MOMENT, C.MIDI, 2, 7, 0, C.CF_PC, 0.0, 127.0),
    lk(C.EXP1A, C.ALL, C.PRESS, C.PARAM, 4, 2, 2, 0, 0.0, 100.0), lk(C.MIDI_KEY + 7, C.ALL, C.PRESS, C.MIDI, 15, 7, 1, 0, 10.0, 90.0),
    lk(C.MOD1 + 1, C.ALL, C.PRESS, C.PARAM, 0, 0, 0, C.CF_ORDER, -1.0, 1.0), lk(C.A, C.PRESET, C.PRESS | C.WHEN_ALT, C.FN, -1, 9),
    lk(C.TOE, C.ALL, C.PRESS, C.FN, -1, 7), lk(C.B, C.STOMP, C.PRESS, C.SCENE_ACT, -1, C.SCENE_NEXT),
    lk(C.C, C.STOMP, C.PRESS, C.MOD_TRIG, -1, 3), lk(C.EXT1, C.ALL, C.PRESS, C.NOTHING, -1, 0),
    lk(C.D, C.STOMP, C.HOLD | C.WHEN_ALT, C.FN, -1, 12),            # the alternate flag on a key that may have it
    lk(C.TOE, C.ALL, C.PRESS | C.WHEN_ALT, C.FN, -1, 5),            # ... and on one that may not
]
tl = tail(['Drive', 'ç ñ', 'abc\0def', '', 'EIGHTCHR', 'x'], [1, 2, 3, 4, 5, 7], [0x77, 0x13, 0x22, 0, 0x41, 0x14], [1, 2, 3, 4, 5, 15])
raw = {
    'valid': body(valid, tl),
    'no tail': bytes([2]) + valid[0] + valid[1],
    'tail without keymodes': bytes([1]) + valid[0] + tail(['A'] * 6, [1] * 6),
    'tail cut in a label': bytes([1]) + valid[0] + bytes([5, 3]) + b'ab',
    'keymodes cut': bytes([1]) + valid[0] + tail(None, None, [0x11, 0x22, 0x33]),
    'scene colours cut': bytes([1]) + valid[0] + tail(None, None, [0] * 6, [9, 9]),
    'empty table': bytes([0]) + tail(),
    'a label longer than 8': bytes([0]) + bytes([3, 12]) + b'123456789012' + tail()[2:],
    'dropped: bad key': body([lk(99, 7, 0, C.FN, -1, 1), lk(C.MIDI_KEY + 68, 7, 0, C.FN, -1, 1), lk(C.MIDI_KEY + 0, 7, 0, C.FN, -1, 1)]),
    'dropped: bad action': body([lk(C.A, 2, 0, 0, -1, 1), lk(C.A, 2, 0, 8, -1, 1)]),
    'dropped: bad when': body([lk(C.A, 2, 3, C.FN, -1, 1)]),
    'dropped: param slot / knob': body([lk(C.A, 2, 0, C.PARAM, 12, 0, off=0, on=1), lk(C.A, 2, 0, C.PARAM, 1, 15, off=0, on=1),
                                       lk(C.A, 2, 0, C.PARAM, -1, 1, off=0, on=1), lk(C.A, 2, 0, C.PARAM, 1, 200, 0, C.CF_ORDER, 0, 1)]),
    'dropped: block slot': body([lk(C.A, 2, 0, C.BLOCK, -1, 0), lk(C.A, 2, 0, C.BLOCK, 11, 0), lk(C.A, 2, 0, C.BLOCK, 12, 0)]),
    'dropped: midi': body([lk(C.A, 2, 0, C.MIDI, 16, 1, 0, 0, 0, 1), lk(C.A, 2, 0, C.MIDI, 0, 128, 0, 0, 0, 1), lk(C.A, 2, 0, C.MIDI, 0, 1, 0, 0, 200, 1),
                           lk(C.A, 2, 0, C.MIDI, 0, 1, 0, 0, 0, -1.0), lk(C.A, 2, 0, C.MIDI, -1, 1, 0, 0, 0, 1)]),
    'dropped: mod trigger': body([lk(C.MOD1, 7, 0, C.MOD_TRIG, -1, 1), lk(C.A, 2, 0, C.MOD_TRIG, -1, 4), lk(C.A, 2, 0, C.MOD_TRIG, -1, 3)]),
    'curve out of range': body([lk(C.EXP2, 7, 0, C.PARAM, 1, 1, 9, 0, 0, 1)]),
    '49 links': body([lk(C.A, 2, 0, C.FN, -1, 1 + i % 5) for i in range(49)]),
    'cut in a link': bytes([2]) + valid[0] + valid[2][:5],
    'cut in the curve': bytes([1]) + lk(C.EXP1A, 7, 0, C.PARAM, 1, 1, 0, 0, 0, 1)[:7],
    'cut in the values': bytes([1]) + lk(C.C, 7, 0, C.PARAM, 1, 1, 0, 0, 0, 1)[:9],
    'no bytes': b'',
}
decoded = []
for name, b in raw.items():
    t = C.Table.decode(b)
    decoded.append(dict(name=name, hex=b.hex(), view=view(t)))

# queries on the valid table and on a global one
t = C.Table.decode(raw['valid'])
g = C.Table([C.Link(C.A, C.STOMP, C.PRESS, C.FN, -1, 8), C.Link(C.A, C.STOMP, C.HOLD, C.FN, -1, 9), C.Link(C.B, C.ALL, C.PRESS, C.NOTHING, -1, 0),
             C.Link(C.B, C.STOMP, C.HOLD, C.SCENE_ACT, -1, 1), C.Link(C.C, C.ALL, C.PRESS, C.FN, -1, 10)])
queries = dict(
    of=[[k, m, t.of(k, m)] for k in (C.A, C.B, C.C, C.D, C.TOE, C.EXP1A, C.MIDI_KEY + 7, 40) for m in (C.PRESET, C.STOMP, C.SCENE, C.ALL)],
    group=[[k, m, h, t.group(k, m, h)] for k in (C.A, C.B, C.D) for m in (C.PRESET, C.STOMP, C.SCENE) for h in (0, 1)],
    midi_keys=t.midi_keys(),
    mode_of=[[k, m, gl, t.mode_of(k, m, gl)] for k in range(8) for m in (C.PRESET, C.STOMP, C.SCENE) for gl in (False, True)],
    inherited=[[k, m, C.inherited(t, g, k, m)] for k in (C.A, C.B, C.C, C.D) for m in (C.PRESET, C.STOMP, C.SCENE)],
    runs=[[k, m, [[link_view(l), gl] for l, gl in C.runs(t, g, k, m)]] for k in (C.A, C.B, C.C, C.D) for m in (C.PRESET, C.STOMP, C.SCENE)],
    no_global=[[k, C.inherited(t, None, k, C.STOMP)] for k in (C.A, C.B)],
    global_ok=[C.global_ok(l) for l in t.links], new_link=[link_view(C.new_link(k, C.SCENE)) for k in (C.A, C.TOE, C.EXP1A)],
    chunk=g.chunk().hex(),
)
queries['from_chunk'] = [dict(hex=h, view=view(C.Table.from_chunk(bytes.fromhex(h)))) for h in
                         (g.chunk().hex(), g.chunk().hex()[:-4], '0b0000', '0c' + g.chunk().hex()[2:], '', g.chunk().hex() + 'ff')]

# blocks for the editing and describe cases
blocks = [C.Block(1, 4, 'Plexi', [C.Param(0, 5, 'Gain', 0.0, 10.0, 0.5), C.Param(1, 2, 'Level', -12.0, 12.0, 0.1), C.Param(2, 9, 'Mode', 0.0, 3.0, 1.0)]),
          C.Block(3, 2, 'Delay', [C.Param(0, 0, 'Time', 10.0, 2000.0, 1.0)])]
blk_json = [dict(slot=b.slot, menu=b.menu, name=b.name, params=[dict(index=p.index, knob=p.knob, name=p.name, min=p.min, max=p.max, step=p.step) for p in b.params]) for b in blocks]

edits = []
base = C.Table.decode(raw['valid'])
ops = [
    ['add', dict(key=C.EXP2, modes=7, when=0, action=C.FN, slot=-1, arg=0)], ['set_param', 14, 0, 1, [0.1, 0.2, 5.0]], ['set_param', 0, 1, 0, [0.0] * 20],
    ['set_param', 2, 0, 2, None], ['set_param', 1, 0, 0, [10.0, 0, 0, 0, 0, 10.0]], ['set_midi', 0, False], ['set_midi', 5, True], ['set_midi', 3, False],
    ['set_simple', 8, C.BLOCK, 4, 1], ['set_simple', 8, C.FN, 4, 2], ['own', 1, C.STOMP], ['own', 0, C.PRESET], ['own', 8, C.STOMP],
    ['remove', 2, C.SCENE], ['remove', 1, C.PRESET], ['remove', 0, C.STOMP], ['set_mode', 0, C.STOMP, 1], ['set_mode', 0, C.STOMP, 0], ['set_mode', 0, C.PRESET, -1],
    ['set_mode', 3, C.SCENE, 1], ['label', 2, 'Ñandú longer'], ['colour', 4, 6], ['scene_colour', 1, 5],
]
for op in ops:
    k = op[0]
    try:
        if k == 'add':
            base.add(C.Link(**op[1]))
        elif k == 'set_param':
            C.set_param(base.links[op[1]], blocks[op[2]], blocks[op[2]].params[op[3]], op[4])
        elif k == 'set_midi':
            C.set_midi(base.links[op[1]], op[2])
        elif k == 'set_simple':
            C.set_simple(base.links[op[1]], op[2], op[3], op[4])
        elif k == 'own':
            base.own(op[1], op[2])
        elif k == 'remove':
            base.remove(op[1], op[2])
        elif k == 'set_mode':
            base.set_mode(op[1], op[2], op[3])
        elif k == 'label':
            base.label[op[1]] = op[2]
        elif k == 'colour':
            base.colour[op[1]] = op[2]
        elif k == 'scene_colour':
            base.scene_colour[op[1]] = op[2]
        err = None
    except ValueError:
        err = 'full'
    edits.append(dict(op=op, error=err, view=view(base)))
# the table full: add and own refused
full = C.Table([C.Link(C.A, C.STOMP, C.PRESS, C.FN, -1, 1 + i % 5) for i in range(48)])
full_cases = []
for k, call in (('add', lambda: full.add(C.Link())), ('own', lambda: full.own(0, C.PRESET)), ('own_every', lambda: full.own(0, C.STOMP))):
    try:
        call()
        err = None
    except ValueError:
        err = 'full'
    full_cases.append(dict(op=k, error=err, count=len(full.links)))
full.links[0].modes = C.STOMP | C.PRESET

# describe
def desc(index, origin, tbl, blocks_, tag=C.TAG, tbl_bytes=None):
    b = struct.pack('<Ii', index, origin)
    if origin < 0:
        return b
    tb = tbl_bytes if tbl_bytes is not None else tbl.encode()
    b += struct.pack('<BH', tag, len(tb)) + tb + bytes([len(blocks_)])
    for bl in blocks_:
        nb = bl.name.encode('latin-1')
        b += struct.pack('<BbB', bl.slot, bl.menu, len(nb)) + nb + bytes([len(bl.params)])
        for p in bl.params:
            pn = p.name.encode('latin-1')
            b += bytes([p.knob, len(pn)]) + pn + struct.pack('<3f', p.min, p.max, p.step)
    return b


def desc_view(r):
    try:
        index, origin, tbl, bl = C.parse_describe(r)
    except Exception:
        return dict(error=True)
    return dict(index=index, origin=origin, table=view(tbl), blocks=[dict(slot=b.slot, menu=b.menu, name=b.name, params=[dict(index=p.index, knob=p.knob, name=p.name, min=p.min, max=p.max, step=p.step) for p in b.params]) for b in bl])


dt = C.Table.decode(raw['valid'])
descs = {'ok': desc(5, 0, dt, blocks), 'origin 1': desc(65535, 1, dt, []), 'no preset': desc(7, -1, None, []), 'wrong tag': desc(5, 0, dt, blocks, tag=7),
         'malformed table': desc(5, 0, None, blocks, tbl_bytes=bytes([3, 1, 2])), 'cut blocks': desc(5, 0, dt, blocks)[:-9], 'accents': desc(5, 0, dt, [C.Block(2, 1, 'Café ñ', [C.Param(0, 1, 'Ré', 0, 1, 0.1)])])}
describes = [dict(name=n, hex=b.hex(), view=desc_view(b)) for n, b in descs.items()]

# link_param, quantize
lp = []
for l in (C.Link(C.A, 2, 0, C.PARAM, 1, 2), C.Link(C.A, 2, 0, C.PARAM, 1, 1, 0, C.CF_ORDER), C.Link(C.A, 2, 0, C.PARAM, 1, 9, 0, C.CF_ORDER),
          C.Link(C.A, 2, 0, C.PARAM, 1, 7), C.Link(C.A, 2, 0, C.PARAM, 5, 0), C.Link(C.A, 2, 0, C.FN, 1, 2), C.Link(C.A, 2, 0, C.PARAM, 3, 0)):
    p = C.link_param(l, blocks)
    lp.append(dict(link=link_view(l), param=None if p is None else p.index, of_block=None if p is None else next(b.slot for b in blocks if p in b.params)))
quant = [[mn, mx, st, v, C.Param(0, 0, '', mn, mx, st).quantize(v)] for mn, mx, st in ((0.0, 10.0, 0.5), (-12.0, 12.0, 0.1), (0.0, 3.0, 1.0), (5.0, 5.0, 0.0), (0.0, 1.0, -1.0), (10.0, 2000.0, 1.0))
         for v in (-100.0, 0.0, 0.26, 0.74, 2.5, 4.99, 5.5, 7.77, 1e9)]

# the preset's controls chunk
p = W.Preset.decode(b'WP' + bytes([1, 0]))
p.set_controls(C.Table.decode(raw['valid']))
preset_hex = p.encode().hex()

json.dump(dict(decoded=decoded, queries=queries, blocks=blk_json, edits=edits, full=full_cases, describes=describes, link_param=lp, quantize=quant,
               preset_hex=preset_hex, base_hex=raw['valid'].hex()), sys.stdout)
