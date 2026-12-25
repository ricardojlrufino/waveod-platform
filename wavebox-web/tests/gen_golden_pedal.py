"""Reference cases for src/proto/pedal.ts, made with studio/waveod_studio/protocol.py: for each call, the answer(s) the pedal
gives (built here field by field), the requests Python sends and what it returns. Run from wavebox-web: npm run golden"""
import json, math, os, struct, sys
sys.path.insert(0, os.path.join(os.environ.get('WAVEOD_DIR') or os.path.join(os.path.dirname(__file__), '..', '..', 'waveod'), 'studio'))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hashlib
import media_fixtures as M
from waveod_studio import protocol as P
from waveod_studio import controls as CT
from waveod_studio import irs as IRS
from waveod_studio import wvlib as WVL
from waveod_studio.usb import htmidi as h


SCREEN_ROW = lambda y: bytes((y * 31 + i) & 255 for i in range(480 * 4))


class Fake:
    """a port that answers each request with the next canned payload; the flash and the screen answer by themselves"""
    def __init__(self, replies, flash=None, screen=False):
        self.replies, self.out, self.sent, self.rx = list(replies), [], [], h.Reassembler()
        self.flash, self.screen, self.requests = flash, screen, []

    def wait(self, seconds):
        pass

    def send(self, p):
        self.sent.append(p)
        r = self.rx.feed(p)
        if r and r[0] in (h.FLAG_REQ, h.FLAG_DATA):
            self.requests.append((r[1], r[2], r[0]))
            if self.flash is not None and r[1] == P.FLASH:
                off, n = struct.unpack('<II', r[2])
                base, img = self.flash
                body = img[off - base:off - base + n].ljust(n, b'\0')
                reply = (P.FLASH, struct.pack('<II', off, n) + body)
            elif self.screen and r[1] == P.SCREEN:
                y, n = struct.unpack('<II', r[2])
                n = min(n, 272 - y)
                reply = (P.SCREEN, struct.pack('<II', y, n) + b''.join(SCREEN_ROW(y + k) for k in range(n)))
            elif self.replies:
                reply = self.replies.pop(0)
            else:
                return
            self.out += h.packets(h.message(reply[0], reply[1]), h.FLAG_DATA)

    def receive(self):
        out, self.out = self.out, []
        return out


def run(call, replies, flash=None, screen=False):
    f = Fake(replies, flash, screen)
    p = P.Pedal(transport=f, timeout=1.0)
    try:
        res = call(p)
        err = None
    except WVL.LibraryError:
        res, err = None, 'LibraryError'
    except P.NotWaveod:
        res, err = None, 'NotWaveod'
    except P.PedalError:
        res, err = None, 'PedalError'
    return f, res, err


def clean(x):
    if isinstance(x, (bytes, bytearray)):
        return {'hex': bytes(x).hex()}
    if isinstance(x, float) and math.isnan(x):
        return None
    if isinstance(x, dict):
        return {k: clean(v) for k, v in x.items()}
    if isinstance(x, (list, tuple)):
        return [clean(v) for v in x]
    return x


cases = []


def case(name, call, replies=(), method=None, flash=None, screen=False):
    f, res, err = run(call, replies, flash, screen)
    cases.append(dict(name=name, method=method or name.split(':')[0], replies=[[c, p.hex()] for c, p in replies],
                      requests=[[c, p.hex(), fl] for c, p, fl in f.requests], result=clean(res), error=err,
                      flash=None if flash is None else dict(base=flash[0], hex=flash[1].hex()), screen=screen))


def text(s):
    b = s.encode('utf-8')
    return bytes([len(b)]) + b


def pname(s):
    return s.encode('latin-1').ljust(17, b'\0')


# info
ver = b'waveod 0.5.0-test'.ljust(24, b'\0')
case('info', lambda p: p.info(), [(P.INFO, b'WVOD' + struct.pack('<HHHB', 24, 240, 7, 1) + b'\0' + struct.pack('<4I', 64, 30, 34, 5) + ver)])
case('info:wrong magic', lambda p: p.info(), [(P.INFO, b'XXXX' + bytes(60))] * 2, 'info')

# presets
ents = b''.join(bytes([o, pl]) + pname(n) for o, pl, n in ((0, 0, 'Clean ç'), (1, 1, 'Crunch'), (2, 2, '')))
case('presets', lambda p: p.presets(), [(P.LIST, struct.pack('<HH', 3, 1) + ents)])

# get / put / load / move / copy / erase
data = bytes(range(40))
case('get', lambda p: dict(zip(('origin', 'data'), p.get(5))), [(P.GET, struct.pack('<IiI', 5, 0, len(data)) + data)])
case('get:wrong index', lambda p: p.get(5), [(P.GET, struct.pack('<IiI', 6, 0, 0))], 'get')
case('get:refused', lambda p: p.get(5), [(P.GET, struct.pack('<IiI', 5, -12, 0))], 'get')
case('put', lambda p: p.put(3, data), [(P.PUT, struct.pack('<Ii', 3, 0))])
case('put:full', lambda p: p.put(3, data), [(P.PUT, struct.pack('<Ii', 3, -22))], 'put')
case('load', lambda p: p.load(9), [(P.LOAD, b'')])
case('move', lambda p: p.move(2, 7), [(P.MOVE, struct.pack('<IIi', 2, 7, 0))])
case('move:refused', lambda p: p.move(2, 7), [(P.MOVE, struct.pack('<IIi', 2, 7, -10))], 'move')
case('copy', lambda p: p.copy(1, 4), [(P.COPY, struct.pack('<IIi', 1, 4, 0))])
case('erase', lambda p: p.erase(12), [(P.ERASE, struct.pack('<Ii', 12, 0))])
case('erase:refused', lambda p: p.erase(12), [(P.ERASE, struct.pack('<Ii', 12, -11))], 'erase')

# flash status
case('flash_status', lambda p: p.flash_status(), [(P.FLASH_STATUS, struct.pack('<I3hBB', 0xEF4017, 0x1c, -1, 0x60, 1, 18) + struct.pack('<3h', 0x1c, 0x02, 0x60) + b'locked\0')])

# meters: with the pools and two modulated parameters, temperature unknown
m = struct.pack('<6f', 0.5, 0.25, 0.75, 1.5, float('nan'), 792.0)
m += b''.join(struct.pack('<II', u, s) for u, s in ((100, 400), (10, 20), (5, 6), (7, 8)))
m += bytes([2]) + bytes([1, 3, 2]) + struct.pack('<3f', 0.5, 0.0, 1.0) + bytes([2, 4, 1]) + struct.pack('<3f', 0.25, -1.0, 1.0)
case('meters', lambda p: p.meters(), [(P.METERS, m)])
case('meters:no pools', lambda p: p.meters(), [(P.METERS, struct.pack('<6f', 0.1, 0.2, 0.3, 0.4, 36.55, 600.0))], 'meters')

# rig, with the lanes, the bpm and the scenes
rig = struct.pack('<IIHBBH', 77, 3, 5, 1, 80, 120) + bytes([2, 1, 3]) + bytes([1, 2, 3, 4, 5, 6])
rig += bytes([1, 1]) + text('Lead') + b''.join(text(s) for s in ('A', 'B', '', 'D'))
rig += bytes([3]) + bytes([0, 1, 255])
rig += bytes([2])
rig += bytes([0, 1, 4]) + struct.pack('<hIb', 2, 0xDEADBEEF, 5) + bytes([0, 2]) + text('Fuzz') + text('Drive')
rig += bytes([1, 0, 8]) + struct.pack('<hIb', -1, 0, -1) + bytes([4, 0]) + text('') + text('')
rig += bytes([1]) + bytes([2, 1])              # tag 1: the lanes, 2 rows, holds
for _ in range(3):
    rig += bytes([1, 2, 3, 4]) + bytes([5, 6, 7, 8, 9]) + bytes([1, 2, 3, 4, 5, 6]) + bytes([5])
rig += bytes([9, 8, 7, 6, 5, 4]) + bytes([x & 255 for x in range(-1, 17)])
rig += bytes([2]) + struct.pack('<HH', 100, 0)
rig += bytes([3]) + struct.pack('<4H', 3, 5, 0, 1) + bytes([1, 2, 6]) + struct.pack('<4f', 0.0, 0.25, 0.5, 1.0)
case('rig', lambda p: p.rig(), [(P.RIG, rig)])

# block
prm = lambda knob, flags, mn, mx, st, df, v, name, tx, opts=(): bytes([knob, flags]) + struct.pack('<5f', mn, mx, st, df, v) + text(name) + text(tx) + bytes([len(opts)]) + b''.join(text(o) for o in opts)
blk = struct.pack('<Ii', 4, 0) + bytes([2]) + prm(0, 1, 0, 100, 1, 50, 25, 'Gain', '25%') + prm(1, 2, 0, 2, 1, 1, 1, 'Mode', 'B', ('A', 'B', 'C'))
case('block', lambda p: p.block(4), [(P.BLOCK, blk)])
case('block:missing', lambda p: p.block(4), [(P.BLOCK, struct.pack('<Ii', 4, -1) + bytes([0]))], 'block')

# catalog in two pages
it = lambda index, id_, kind, name, tp: struct.pack('<HIB', index, id_, kind) + text(name) + text(tp)
page1 = struct.pack('<III', 2, 3, 0) + bytes([2]) + it(0, 0x11, 0, 'Plexi', 'Amp') + it(1, 0x22, 2, 'Mod é', 'Fx')
page2 = struct.pack('<III', 2, 3, 2) + bytes([1]) + it(2, 0x33, 1, 'Built', 'Fx')
case('catalog', lambda p: p.catalog(2), [(P.CATALOG, page1), (P.CATALOG, page2)])

# edit: a parameter (answer with the parameter), a scene name (with text), a refusal
ed = struct.pack('<IiI', 0, 0, 9) + prm(2, 0, 0, 10, 0.5, 5, 7.5, 'Level', '7.5')
case('edit:param', lambda p: p.edit(P.EDIT_PARAM, 3, 2, 0, 7.5), [(P.EDIT, ed)], 'edit')
case('edit:name', lambda p: p.edit(P.EDIT_NAME, 0, 0, 0, 0.0, 'Solo ç'), [(P.EDIT, struct.pack('<IiI', 0, 0, 10))], 'edit')
case('edit:refused', lambda p: p.edit(P.EDIT_PLACE, -1, 4, 2), [(P.EDIT, struct.pack('<IiI', 0, -3, 10))], 'edit')

# settings: some of each kind, the EQ, a temperature unknown
def srec(sid, flags, v, lo, hi, st):
    return bytes([sid, flags, 0, 0]) + struct.pack('<4f', v, lo, hi, st)
recs = [srec(1, 0, 1.0, 0, 2, 1), srec(41, 0, 2.0, 0, 4, 1), srec(48, 1, 41.37, 0, 120, 0.1), srec(49, 1, float('nan'), 0, 120, 0.1),
        srec(64, 0, -3.5, -12, 12, 0.5), srec(66, 0, 2.0, -12, 12, 0.5), srec(35, 0, 7.4, 0, 10, 1)]
sett = bytes([len(recs), 0, 0, 0]) + b''.join(recs)
case('settings', lambda p: p.settings(), [(P.SETTINGS, sett)])
case('set_settings', lambda p: p.set_settings({'input_level': 3, 'eq': {'2': -1.5}}), [(P.SETTINGS_PUT, struct.pack('<iI', 0, 0) + sett)])
case('set_settings:refused', lambda p: p.set_settings({'input_level': 9}), [(P.SETTINGS_PUT, struct.pack('<iI', -12, 2) + sett)], 'set_settings')

# describe and the global control table
def tview(t):
    return dict(links=[{k: getattr(l, k) for k in CT.Link.__slots__} for l in t.links], colour=list(t.colour), label=list(t.label),
                keymode=list(t.keymode), scene_colour=list(t.scene_colour), hex=t.encode().hex())


def dview(r):
    t, blocks = r
    return dict(table=tview(t), blocks=[dict(slot=b.slot, menu=b.menu, name=b.name, params=[dict(index=q.index, knob=q.knob, name=q.name, min=q.min, max=q.max, step=q.step) for q in b.params]) for b in blocks])


tbl = CT.Table([CT.Link(CT.A, CT.STOMP, CT.PRESS, CT.FN, -1, 8), CT.Link(CT.C, CT.ALL, CT.PRESS, CT.PARAM, 1, 3, 0, 0, 0.25, 0.75),
                CT.Link(CT.EXP1A, CT.ALL, CT.PRESS, CT.MIDI, 2, 7, 1, 0, 0.0, 127.0)], [1, 2, 3, 4, 5, 6], ['A', 'Sólo', '', '', '', ''], [0x77, 0, 0, 0, 0, 0], [1, 0, 0, 0, 0, 7])
tb = tbl.encode()
dblocks = bytes([1]) + struct.pack('<BbB', 1, 4, 5) + b'Plexi' + bytes([2]) + bytes([5, 4]) + b'Gain' + struct.pack('<3f', 0.0, 10.0, 0.5) + bytes([2, 5]) + b'Level' + struct.pack('<3f', -12.0, 12.0, 0.1)
dok = struct.pack('<IiBH', 5, 0, CT.TAG, len(tb)) + tb + dblocks
case('describe', lambda p: dview(p.describe(5)), [(P.DESCRIBE, dok)])
case('describe:wrong index', lambda p: p.describe(6), [(P.DESCRIBE, dok)], 'describe')
case('describe:no preset', lambda p: p.describe(5), [(P.DESCRIBE, struct.pack('<Ii', 5, -1))], 'describe')
case('describe:malformed table', lambda p: p.describe(5), [(P.DESCRIBE, struct.pack('<IiBH', 5, 0, CT.TAG, 3) + bytes([3, 1, 2]) + bytes([0]))], 'describe')
case('global_controls', lambda p: tview(p.global_controls()), [(P.GLOBAL, tbl.chunk())])
case('global_controls:none', lambda p: p.global_controls(), [(P.GLOBAL, b'')], 'global_controls')
case('set_global_controls', lambda p: p.set_global_controls(tbl), [(P.GLOBAL_PUT, struct.pack('<i', 0))])
case('set_global_controls:refused', lambda p: p.set_global_controls(tbl), [(P.GLOBAL_PUT, struct.pack('<i', -22))], 'set_global_controls')

# favorites (protocol 17)
frec = lambda key, flags, menu, index, fid, missing, name: struct.pack('<BBbhIB', key, flags, menu, index, fid, missing) + text(name)
fp1 = struct.pack('<IIB', 3, 0, 2) + frec(0, 1, 4, 3, 0x11, 0, 'Crunch') + frec(1, 0, 4, 5, 0x22, 1, 'Ñandú')
fp2 = struct.pack('<IIB', 3, 2, 1) + frec(7, 0, 2, -1, 0x33, 0, 'Plate')
case('favorites', lambda p: p.favorites(), [(P.FAVORITES, fp1), (P.FAVORITES, fp2)])
case('favorites:empty', lambda p: p.favorites(), [(P.FAVORITES, struct.pack('<IIB', 0, 0, 0))], 'favorites')
case('favorites:stops on an empty page', lambda p: p.favorites(), [(P.FAVORITES, struct.pack('<IIB', 5, 0, 1) + frec(0, 0, 1, 0, 1, 0, 'A')), (P.FAVORITES, struct.pack('<IIB', 5, 1, 0))], 'favorites')
frecord = b'WF\x01\x00' + bytes(range(30))
case('favorite_get', lambda p: p.favorite_get(3), [(P.FAV_GET, struct.pack('<II', 3, len(frecord)) + frecord)])
case('favorite_get:none', lambda p: p.favorite_get(9), [(P.FAV_GET, struct.pack('<II', 9, 0))], 'favorite_get')
case('favorite_put', lambda p: p.favorite_put(3, frecord), [(P.FAV_PUT, struct.pack('<Ii', 3, 0))])
case('favorite_put:new', lambda p: p.favorite_put(P.FAV_NEW, frecord), [(P.FAV_PUT, struct.pack('<Ii', 12, 0))], 'favorite_put')
case('favorite_put:full', lambda p: p.favorite_put(P.FAV_NEW, frecord), [(P.FAV_PUT, struct.pack('<Ii', 0, -2))], 'favorite_put')
case('favorite_put:refused', lambda p: p.favorite_put(3, frecord), [(P.FAV_PUT, struct.pack('<Ii', 3, -12))], 'favorite_put')
case('favorite_of', lambda p: p.favorite_of(2, 'Mi Solo ñandú extra long name'), [(P.FAV_OF, struct.pack('<IiI', 2, 0, len(frecord)) + frecord)])
case('favorite_of:refused', lambda p: p.favorite_of(2, 'x'), [(P.FAV_OF, struct.pack('<IiI', 2, -1, 0))], 'favorite_of')
case('favorite_apply', lambda p: p.favorite_apply(3, 4), [(P.FAV_APPLY, struct.pack('<Ii', 3, 4))])
case('favorite_apply:cell', lambda p: p.favorite_apply(3, -1, 7), [(P.FAV_APPLY, struct.pack('<Ii', 3, 9))], 'favorite_apply')
case('favorite_apply:no model', lambda p: p.favorite_apply(3, 4), [(P.FAV_APPLY, struct.pack('<Ii', 3, -2))], 'favorite_apply')
case('favorite_apply:failed', lambda p: p.favorite_apply(3, 4), [(P.FAV_APPLY, struct.pack('<Ii', 3, -5))], 'favorite_apply')
case('apply_record', lambda p: p.apply_record(frecord, 2, -1), [(P.FAV_APPLY, struct.pack('<Ii', 0xFFFFFFFF, 2))])
case('apply_record:no model', lambda p: p.apply_record(frecord), [(P.FAV_APPLY, struct.pack('<Ii', 0xFFFFFFFF, -2))], 'apply_record')
case('apply_record:bad', lambda p: p.apply_record(frecord), [(P.FAV_APPLY, struct.pack('<Ii', 0xFFFFFFFF, -12))], 'apply_record')
case('apply_record:no room', lambda p: p.apply_record(frecord), [(P.FAV_APPLY, struct.pack('<Ii', 0xFFFFFFFF, -3))], 'apply_record')

# ---- everything else of group 0xF (but the drums)
def lview(lib):
    return [dict(id=m.id, menu=m.menu, name=m.name, category=m.category, flags=m.flags, params=m.params, state=m.state, buffer=m.buffer, elf=m.elf.hex()) for m in lib.modules]


# the clock tree, the flash lock test
regs = [(0x400fc000, 0x1111, 0x2222), (0x400d8000, 0xaaaa, 0xbbbb)]
ck = bytes([16, 2, 12, 0]) + struct.pack('<II', 600000000, 792000000) + b''.join(struct.pack('<3I', *r) for r in regs)
ck = ck[:16].ljust(16, b'\0') + b''.join(struct.pack('<3I', *r) for r in regs) + b'PLL ok\0'
case('clocks', lambda p: p.clocks(), [(P.CLOCKS, ck)])
case('clocks:short', lambda p: p.clocks(), [(P.CLOCKS, bytes(8))] * 2, 'clocks')
lt = struct.pack('<iiiIiI', 2, 0, -3, 0xFFFFFFFF, 1, 0x1234) + bytes([1, 2, 3, 4, 5, 6])
case('lock_test', lambda p: p.lock_test(), [(P.LOCK_TEST, lt)])
case('lock_test:short', lambda p: p.lock_test(), [(P.LOCK_TEST, bytes(10))], 'lock_test')

# latency
lat = lambda seq, status, route, runs, level, total=5, buffers=128, rate=48000, mean=96.0: struct.pack('<IBBBb4f', seq, status, route, runs, level, 90.0, 100.0, mean, 0.5)[:8] + struct.pack('<4f', 90.0, 100.0, mean, 0.5) + struct.pack('<HHI', total, buffers, rate)
lat = lambda seq, status, route, runs, level, total=5, buffers=128, rate=48000, mean=96.0: struct.pack('<IBBBb', seq, status, route, runs, level) + struct.pack('<4f', 90.0, 100.0, mean, 0.5) + struct.pack('<HHI', total, buffers, rate)
case('latency_result', lambda p: p.latency_result(), [(P.LATENCY_GET, lat(3, 2, 1, 5, -12))])
case('latency_result:no rate', lambda p: p.latency_result(), [(P.LATENCY_GET, lat(3, 4, 0, 0, -50, rate=0))], 'latency_result')
case('measure_latency', lambda p: p.measure_latency(P.LAT_ROUTES['AUX']), [(P.LATENCY, struct.pack('<i', 0)), (P.LATENCY_GET, lat(1, 1, 4, 0, 0)), (P.LATENCY_GET, lat(1, 1, 4, 3, 0)), (P.LATENCY_GET, lat(1, 2, 4, 5, -9))])
case('measure_latency:not started', lambda p: p.measure_latency(0), [(P.LATENCY, struct.pack('<i', -21))], 'measure_latency')
prog = []
case('measure_latency:progress', lambda p: (p.measure_latency(3, progress=lambda a, b: prog.append([a, b])), prog)[1], [(P.LATENCY, struct.pack('<i', 0)), (P.LATENCY_GET, lat(1, 1, 3, 1, 0)), (P.LATENCY_GET, lat(1, 3, 3, 5, 0))], 'measure_latency')
calls = []
def cancelling():
    calls.append(1)
    return len(calls) >= 2
case('measure_latency:cancelled', lambda p: p.measure_latency(0, cancel=cancelling), [(P.LATENCY, struct.pack('<i', 0)), (P.LATENCY_GET, lat(1, 1, 0, 0, 0)), (P.LATENCY_GET, lat(1, 1, 0, 1, 0)), (P.LATENCY, struct.pack('<i', 0))], 'measure_latency')

# the effect library
lib = WVL.Library()
lib.add(M.drive())
lib.add(M.delay())
image = lib.pack()
LIB_AT = 0x2A0000
linfo = lambda total, cap=0x20000, crc=0xCAFE: struct.pack('<4I', LIB_AT, cap, total, crc)
case('library_info', lambda p: p.library_info(), [(P.LIB_INFO, linfo(len(image)))])
case('library', lambda p: lview(p.library()), [(P.LIB_INFO, linfo(len(image)))], flash=(LIB_AT, image))
case('library:none', lambda p: lview(p.library()), [(P.LIB_INFO, linfo(0))], 'library')
case('library:broken', lambda p: p.library(), [(P.LIB_INFO, linfo(len(image)))], 'library', flash=(LIB_AT, b'\xff' * len(image)))
case('write_library', lambda p: p.write_library(image[:9000]), [(P.LIB_INFO, linfo(0))] + [(P.LIB_WRITE, struct.pack('<Ii', o, 0)) for o in (0, 0x1000, 0x2000)] + [(P.LIB_COMMIT, struct.pack('<i', 0))])
wprog = []
case('write_library:progress', lambda p: (p.write_library(image[:5000], progress=lambda a, b: wprog.append([a, b])), wprog)[1], [(P.LIB_INFO, linfo(0))] + [(P.LIB_WRITE, struct.pack('<Ii', o, 0)) for o in (0, 0x1000)] + [(P.LIB_COMMIT, struct.pack('<i', 0))], 'write_library')
case('write_library:too big', lambda p: p.write_library(image[:9000]), [(P.LIB_INFO, linfo(0, cap=0x1000))], 'write_library')
case('write_library:write refused', lambda p: p.write_library(image[:9000]), [(P.LIB_INFO, linfo(0)), (P.LIB_WRITE, struct.pack('<Ii', 0, 0)), (P.LIB_WRITE, struct.pack('<Ii', 0x1000, -23))], 'write_library')
case('write_library:wrong offset', lambda p: p.write_library(image[:9000]), [(P.LIB_INFO, linfo(0)), (P.LIB_WRITE, struct.pack('<Ii', 0x800, 0))], 'write_library')
case('write_library:check failed', lambda p: p.write_library(image[:3000]), [(P.LIB_INFO, linfo(0)), (P.LIB_WRITE, struct.pack('<Ii', 0, 0)), (P.LIB_COMMIT, struct.pack('<i', -12))], 'write_library')

# Clone slots
cn = bytes(80) + b''.join((n.encode('latin-1') if n else b'').ljust(17, b'\0') for n in ['Fender', 'Plexi', '', 'Ç', '', '', '', '', '', 'Last'])
case('clone_names', lambda p: p.clone_names(), [(P.CLONE_NAMES, cn)])
ce = lambda kind, named, rate, loud, crc, flags, name: bytes([kind, named, 0, 0]) + struct.pack('<ffII', rate, loud, crc, flags) + name.encode('latin-1').ljust(20, b'\0')
cl = ce(0, 0, 0, 0, 0, 0, '') + ce(1, 1, 0, 0, 0, 0, 'Original') + ce(2, 1, 44100.0, -18.5, 0xABCD, 3, 'NAM 44k') + ce(3, 1, 48000.0, -20.0, 7, 0, 'NAM 48k') + ce(4, 0, 44100.0, 0.0, 1, 2, 'Broken')
case('clones', lambda p: p.clones(), [(P.CLONES, cl)])
case('clones:ten slots', lambda p: p.clones(), [(P.CLONES, cl + b'\0' * 3)], 'clones')
cdata = bytes(range(200))
case('write_clone', lambda p: p.write_clone(4, 'Mi captura ñ de nombre largo', cdata), [(P.CLONE_ACK, struct.pack('<II', 4, 1))])
case('write_clone:bad slot', lambda p: p.write_clone(20, 'x', cdata), [], 'write_clone')
case('write_clone:not ok', lambda p: p.write_clone(4, 'x', cdata), [(P.CLONE_ACK, struct.pack('<II', 4, 0))], 'write_clone')
case('write_clone:other slot', lambda p: p.write_clone(4, 'x', cdata), [(P.CLONE_ACK, struct.pack('<II', 5, 1))], 'write_clone')

# user IRs
irn = bytes(160) + b''.join(('User IR %d' % n).encode().ljust(17, b'\0') for n in range(1, 21))
case('ir_names', lambda p: p.ir_names(), [(P.IR_NAMES, irn)])
ud = bytes((i * 7) & 255 for i in range(4096))
case('write_ir', lambda p: p.write_ir(3, 'Mi IR ñ with a long name', ud), [(P.IR_ACK, struct.pack('<II', 3, 1))])
case('write_ir:bad slot', lambda p: p.write_ir(20, 'x', ud), [], 'write_ir')
case('write_ir:bad size', lambda p: p.write_ir(3, 'x', ud[:100]), [], 'write_ir')
case('write_ir:not ok', lambda p: p.write_ir(3, 'x', ud), [(P.IR_ACK, struct.pack('<II', 3, 0))], 'write_ir')
case('rename_ir', lambda p: p.rename_ir(7, 'Ñew name that is long'), [])
case('rename_ir:bad slot', lambda p: p.rename_ir(-1, 'x'), [], 'rename_ir')
ufs = M.flash_user_fs()
case('user_irs', lambda p: [None if x is None else dict(name=x['name'], data=x['data'].hex()) for x in p.user_irs()], [], flash=(IRS.FS_BASE, ufs))
# the Clone file system, read through the pedal
cfs = M.flash_clone_fs()
case('clone_data', lambda p: {str(k): None if v is None else dict(name=v['name'], data=v['data'].hex()) for k, v in IRS.clone_slots(lambda off, n: p.dump(IRS.CLONE_FS_BASE + off, n)).items()}, [], flash=(IRS.CLONE_FS_BASE, cfs))

# live, remote controls, the screen
case('live', lambda p: p.live(5, b'WP\x01\x00abc'), [(P.LIVE, struct.pack('<Ii', 5, 0))])
case('live:refused', lambda p: p.live(5, b'WP'), [(P.LIVE, struct.pack('<Ii', 5, -12))], 'live')
case('controls', lambda p: p.controls(['A', 'FS2'], (1, 0, -2, 0), (10, 20), (100, None, 5000)), [(P.CONTROLS, struct.pack('<IHHH', 0, 100, 2048, 4095))])
case('controls:defaults', lambda p: p.controls(), [(P.CONTROLS, struct.pack('<I', 0))], 'controls')
case('controls:touch up', lambda p: p.controls(['MENU'], (0, 0, 0, 3), False, (-5, 0, 3.9)), [(P.CONTROLS, struct.pack('<IHHH', 0, 0, 0, 3))], 'controls')
case('screen', lambda p: dict(size=len(p.screen()), sha=hashlib.sha256(p.screen()).hexdigest()), [], screen=True)

# flash reads
fimg = bytes((i * 13 + 5) & 255 for i in range(0x6000))
case('read_flash', lambda p: p.read_flash(0x100, 0x40), [], flash=(0, fimg))
case('read_flash:wrong length', lambda p: p.read_flash(0x100, 0x40), [(P.FLASH, struct.pack('<II', 0x100, 0x20) + bytes(0x20))] * 4, 'read_flash')
case('read_flash:wrong then right', lambda p: p.read_flash(0x100, 4), [(P.FLASH, struct.pack('<II', 0x100, 4) + bytes(2)), (P.FLASH, struct.pack('<II', 0x100, 4) + b'abcd')], 'read_flash')
dprog = []
case('dump', lambda p: (lambda d: dict(sha=hashlib.sha256(d).hexdigest(), size=len(d), progress=dprog))(p.dump(0x80, 0x4100, progress=lambda a, b: dprog.append([a, b]))), [], flash=(0, fimg))
dcalls = []
def dcancel():
    dcalls.append(1)
    return len(dcalls) >= 2
case('dump:cancelled', lambda p: p.dump(0, 0x6000, cancel=dcancel), [], 'dump', flash=(0, fimg))

json.dump(cases, sys.stdout, indent=0)
