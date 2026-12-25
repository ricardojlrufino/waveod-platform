"""Reference cases for src/proto/wvlib.ts and irs.ts (made with studio/waveod_studio/wvlib.py and irs.py): module descriptors read
from ELFs, libraries packed and parsed, the user IR and Clone file systems. Run from wavebox-web: npm run golden"""
import json, os, struct, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.environ.get('WAVEOD_DIR') or os.path.join(HERE, '..', '..', 'waveod'), 'studio'))
sys.path.insert(0, HERE)
from waveod_studio import irs, wvlib as L
import media_fixtures as M


def mview(m):
    return dict(id=m.id, menu=m.menu, name=m.name, category=m.category, flags=m.flags, params=m.params, state=m.state, buffer=m.buffer, elf=m.elf.hex())


def attempt(f):
    try:
        return dict(result=f(), error=None)
    except L.LibraryError:
        return dict(result=None, error='LibraryError')


elfs = {'drive': M.drive(), 'delay': M.delay(), 'plain': M.plain()}
bad = {
    'not elf': b'hello world',
    'empty': b'',
    'cut': M.drive()[:40],
    'no magic': M.make_elf(3, 0x57030001, 'X', '', [], magic=0x12345678),
    'abi 2': M.make_elf(3, 0x57030001, 'X', '', [], abi=2),
    'a pointer without relocation': M.make_elf(3, 0x57030001, 'X', 'Cat', [], skip_reloc=20),
}
describe = [dict(name=n, hex=e.hex(), **attempt(lambda e=e: mview(L.describe(e)))) for n, e in {**elfs, **bad}.items()]

# a library: add, replace, id and name given, a bad id, remove, pack
lib = L.Library()
steps = []


def step(op, *args):
    try:
        if op == 'add':
            m = lib.add(bytes.fromhex(args[0]), *args[1:])
            res = mview(m)
        else:
            lib.remove(args[0])
            res = None
        err = None
    except L.LibraryError:
        res, err = None, 'LibraryError'
    steps.append(dict(op=op, args=list(args), error=err, result=res, ids=[m.id for m in lib.modules], pack=lib.pack().hex()))


step('add', elfs['drive'].hex())
step('add', elfs['delay'].hex())
step('add', elfs['plain'].hex())
step('add', elfs['drive'].hex(), 0x57030002, 'Second Drive')       # the same ELF under another identifier
step('add', elfs['drive'].hex())                                    # replaces the first
step('add', elfs['drive'].hex(), 0x58030001)                        # not 0x57 in the top byte
step('add', elfs['drive'].hex(), 0x57040001)                        # another menu than the module's
step('add', bad['not elf'].hex())
step('remove', 0x57090007)
step('remove', 0xDEAD)
step('add', elfs['delay'].hex(), None, 'Renamed Echo')
image = lib.pack()
parsed = L.Library.parse(image)
parse_cases = [dict(name='packed', hex=image.hex(), **attempt(lambda: [mview(m) for m in parsed.modules]))]
tweaked = bytearray(image)
tweaked[-3] ^= 1
for name, b in {'empty': b'', 'not a library': b'WXYZ' + bytes(40), 'too short': b'WVLB\0', 'crc': bytes(tweaked), 'total past the end': image[:len(image) - 10]}.items():
    parse_cases.append(dict(name=name, hex=b.hex(), **attempt(lambda b=b: [mview(m) for m in L.Library.parse(b).modules])))
empty_lib = L.Library().pack()

# the file systems
user_fs, clone_fs = M.flash_user_fs(), M.flash_clone_fs()
reader = lambda img: (lambda off, n: img[off:off + n])
user_cases = [dict(name='fs', hex=user_fs.hex(), result=irs.user_slots(reader(user_fs)))]
broken = bytearray(user_fs); broken[0] ^= 0xFF; broken[1] ^= 0xFF
user_cases.append(dict(name='bad magic', hex=bytes(broken).hex(), result=irs.user_slots(reader(bytes(broken)))))
user_cases.append(dict(name='empty flash', hex=(b'\xff' * 0x4000).hex(), result=irs.user_slots(reader(b'\xff' * 0x4000))))
for c in user_cases:
    c['result'] = [None if s is None else dict(name=s['name'], data=s['data'].hex()) for s in c['result']]
clone_cases = []
for name, wanted in (('all', None), ('some', [0, 3, 9, 19, 14, 2, 25, -1])):
    got = irs.clone_slots(reader(clone_fs), wanted)
    clone_cases.append(dict(name=name, wanted=wanted, hex=clone_fs.hex(), result={str(k): None if v is None else dict(name=v['name'], data=v['data'].hex()) for k, v in got.items()}))
no_fs = irs.clone_slots(reader(b'\xff' * 0x4000))
clone_cases.append(dict(name='empty flash', wanted=None, hex=(b'\xff' * 0x4000).hex(), result={str(k): None for k in no_fs}))

samples = [(-1.0 + 2.0 * i / 1023) * (0.5 if i % 3 else 1.5) for i in range(1024)]
samples[10], samples[11], samples[12] = 0.5 / (1 << 23), 1.5 / (1 << 23), 2.5 / (1 << 23)     # halves: round to even
data = irs.pack(samples)
unpacked = irs.unpack(data)

json.dump(dict(describe=describe, steps=steps, parse=parse_cases, user_fs=user_cases, clone_fs=clone_cases, samples=samples, packed=data.hex(),
               unpacked=unpacked, empty_lib=empty_lib.hex()), sys.stdout)
