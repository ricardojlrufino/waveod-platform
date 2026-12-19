"""Fixtures for the library, user IR and Clone tests: module ELFs built by hand (no ARM toolchain here), and the two flash file
systems as the firmware lays them out. Shared by gen_golden_media.py and gen_golden_pedal.py."""
import random, struct

WVFX_MAGIC = 0x58465657


def make_elf(menu, id_, name, category, params, flags=0, state=0x100, buffer=0x40, abi=1, pad=0, magic=WVFX_MAGIC, skip_reloc=None,
             nobits=0):
    """a module as tools/wvfx.py builds it, reduced to what wvlib.describe reads: ER_IROM holds the header words and the pointer to the
    descriptor, ER_SROM the descriptor, the parameters and the strings; .rel.dyn names the region of each pointer"""
    srom = bytearray(36 + 32 * len(params))
    relocs = []                                     # addresses (region 1 << 28 | offset) of pointers into ER_SROM

    def text(s):
        if s is None:
            return 0
        o = len(srom)
        srom.extend(s.encode('latin-1') + b'\0')
        return o

    def packed(opts):
        if opts is None:
            return 0
        o = len(srom)
        srom.extend(b''.join(x.encode('latin-1') + b'\0' for x in opts) + b'\0')
        return o

    def ptr(at, value):
        struct.pack_into('<I', srom, at, value)
        if value and (skip_reloc is None or at != skip_reloc):
            relocs.append(1 << 28 | at)

    struct.pack_into('<III', srom, 0, magic, abi, id_)
    srom[12:16] = bytes([menu, len(params), flags, 0])
    ptr(16, text(name))
    ptr(20, text(category))
    ptr(24, 36 if params else 0)
    struct.pack_into('<II', srom, 28, state, buffer)
    for k, p in enumerate(params):
        at = 36 + 32 * k
        ptr(at, text(p.get('name')))
        struct.pack_into('<4f', srom, at + 4, p['min'], p['max'], p['step'], p['default'])
        srom[at + 20:at + 24] = bytes([p['knob'], p.get('format', 0), p.get('sync', 0), 0])
        ptr(at + 24, packed(p.get('options')))
        ptr(at + 28, text(p.get('unit')))
    while len(srom) % 4:
        srom.append(0)
    irom = bytearray(16 + pad)
    struct.pack_into('<II', irom, 4, WVFX_MAGIC if magic == WVFX_MAGIC else magic, 0)
    struct.pack_into('<I', irom, 12, 0)             # the descriptor is at offset 0 of ER_SROM
    rel = b''.join(struct.pack('<II', a, 1 << 8 | 3) for a in [12] + relocs)
    sym = bytes(16) + struct.pack('<IIIBBH', 0, 1 << 28, 0, 0, 0, 1)
    names = [b'', b'ER_IROM', b'ER_SROM', b'.rel.dyn', b'.symtab', b'.shstrtab', b'ER_IRAM']
    shstr, name_at = b'\0', []
    for n in names[1:]:
        name_at.append(len(shstr))
        shstr += n + b'\0'
    data = [(1, bytes(irom)), (1, bytes(srom)), (9, rel), (2, sym), (3, shstr)]
    body = bytearray(52)
    placed = []
    for typ, d in data:
        while len(body) % 4:
            body.append(0)
        placed.append((typ, len(body), len(d)))
        body += d
    while len(body) % 4:
        body.append(0)
    shoff = len(body)
    secs = [(0, 0, 0, 0)]
    for i, (typ, off, size) in enumerate(placed):
        secs.append((name_at[i], typ, off, size))
    if nobits:
        secs.append((name_at[5], 8, 0, nobits))
    for nm, typ, off, size in secs:
        body += struct.pack('<10I', nm, typ, 0, 0, off, size, 4 if typ == 2 else 0, 0, 4, 16 if typ == 2 else 0)
    body[0:16] = b'\x7fELF\x01\x01\x01' + bytes(9)
    struct.pack_into('<HHI', body, 16, 1, 40, 1)
    struct.pack_into('<I', body, 32, shoff)
    struct.pack_into('<HHHHH', body, 42, 0, 0, 40, len(secs), 5)
    return bytes(body)


def drive():
    return make_elf(3, 0x57030001, 'Test Drive', 'Overdrive', [
        dict(name='Gain', min=0.0, max=10.0, step=0.5, default=5.0, knob=0, format=1, unit='dB'),
        dict(name='Tone', min=-6.0, max=6.0, step=0.1, default=0.0, knob=1, sync=0),
        dict(name='Mode', min=0.0, max=2.0, step=1.0, default=1.0, knob=2, options=['Clean', 'Crunch', 'Lead'])], flags=1, pad=40)


def delay():
    return make_elf(9, 0x57090007, 'Tape Echo', '', [
        dict(name='Time', min=10.0, max=2000.0, step=1.0, default=400.0, knob=0, sync=0x11, unit='ms'),
        dict(name='Mix', min=0.0, max=100.0, step=1.0, default=30.0, knob=1, format=2)], state=0x2000, buffer=0x8000, pad=12000, nobits=64)


def plain():
    return make_elf(5, 0x57050003, None, 'Cab', [], pad=3)


def flash_user_fs():
    """the user IR file system: three directory sectors (sector 1 repeats index 0 and wins), entries marked 'Z'"""
    rng = random.Random(11)
    sector, esize = 0x1000, 0x20
    img = bytearray(b'\xff' * (7 * sector))

    def head(s, index):
        h = s * sector
        struct.pack_into('<HHH', img, h, 0x5AFA, 0, sector)
        img[h + 0x0b], img[h + 0x0c], img[h + 0x0d] = index, 20, esize

    def entry(s, n, block, name, mark=b'Z'):
        e = s * sector + 0x10 + n * esize
        img[e:e + 1] = mark
        struct.pack_into('<H', img, e + 2, block)
        img[e + 8:e + 8 + 17] = name.ljust(17, b'\xff')[:17]

    head(0, 0); head(1, 0); head(2, 1)
    entry(0, 3, 4, b'Stale\0')
    for n, block, name in ((0, 3, b'Plate\0'), (5, 4, b'Hall\0junk'), (19, 5, b'Last\xff\xffx'), (7, 0, b'NoBlock\0'), (9, 0x30, b'TooFar\0'), (11, 3, b'')):
        entry(1, n, block, name)
    entry(1, 8, 4, b'Marked Y\0', b'Y')
    for block in (3, 4, 5):
        img[block * sector:(block + 1) * sector] = bytes(rng.randrange(256) for _ in range(sector))
    return bytes(img)


def flash_clone_fs():
    rng = random.Random(12)
    sector, esize, block_size = 0x100, 0x20, 0x2000
    img = bytearray(b'\xff' * (3 * sector + 4 * block_size))

    def head(s, index):
        h = s * sector
        struct.pack_into('<HHH', img, h, 0x5AFA, 0, sector)
        img[h + 7], img[h + 8] = index, esize
        struct.pack_into('<H', img, h + 0x0a, block_size)

    def entry(s, n, block, name):
        e = s * sector + 0x10 + n * esize
        img[e:e + 1] = b'Z'
        struct.pack_into('<H', img, e + 2, block)
        img[e + 8:e + 8 + 17] = name.ljust(17, b'\0')[:17]

    head(0, 0); head(1, 1); head(2, 2)
    entry(0, 0, 0, b'Fender')
    entry(0, 3, 1, b'Plexi\xffjunk')
    entry(1, 2, 2, b'Slot 10')                      # slot 7 + 2 = 9
    entry(2, 5, 3, b'Slot 19')                      # slot 14 + 5 = 19
    entry(2, 0, 9, b'FarOff')                       # slot 14: its block lies past the area
    for block in range(4):
        a = 3 * sector + block * block_size
        img[a:a + block_size] = bytes(rng.randrange(256) for _ in range(block_size))
    return bytes(img)
