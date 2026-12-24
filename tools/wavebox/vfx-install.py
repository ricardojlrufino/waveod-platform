#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Put .vfx effects (the build for the target vfx-arm64) in the slots of wavebox's store, as the panel would.

    vfx-install.py STORE FILE.vfx ...       install (replaces an installed effect with the same identifier and block)
    vfx-install.py STORE --list             what the slots hold
    vfx-install.py STORE --remove 0xID      empty the slots of an effect
    ... --desktop                           the store of waveod-desktop: the builds for vfx-x86_64

STORE is the file wavebox is given with --store (data/vfx-arm64-store on the box). The effects show up at the next start of
waveod (`waveboxctl restart`); the panel does the same over the link and asks for that restart. Python 3 only.
"""
import base64
import json
import struct
import sys
import zlib

FLASH_AT, VFX_AT, SLOTS, SLOT, ROOM = 0xd00000, 0xd80000, 150, 0x2000, 7980
HEADER = struct.Struct('<4sHHII16sHBBI24s')           # 64 bytes: the container's, and the parts'
PART = struct.Struct('<BBHIII')
BLOCKS = ('gate', 'pre', 'wah', 'drive', 'amp', 'eq', 'mod', 'delay', 'reverb')
TARGET = 'vfx-arm64'
TARGETS = (TARGET, 'gp150')        # wavebox converts a container of the GP-150 when it starts (a64convert.py)
DESKTOP = 'vfx-x86_64'             # --desktop: the store of waveod-desktop, which converts nothing


def container_of(path):
    with open(path, encoding='utf-8') as f:
        doc = json.load(f)
    for want in TARGETS:
        for b in doc.get('builds', []):
            if b.get('target') == want:
                raw = base64.b64decode(b['binary']['data'])
                if raw[:4] != b'VFX\0' and raw[:3] != b'VFX':
                    raise SystemExit('%s: the build is not a container' % path)
                return raw
    raise SystemExit('%s: no build for %s' % (path, ' or '.join(TARGETS)))


def parts_of(c):
    """a container larger than a slot -> its parts, as the panel makes them"""
    step = (ROOM - 80) & ~3
    chunks = [c[i:i + step] for i in range(0, len(c), step)]
    f = list(HEADER.unpack_from(c))
    whole = f[4]
    out = []
    for i, chunk in enumerate(chunks):
        f[0], f[1], f[2], f[3], f[4] = b'VFXP', 1, 80, 80 + len(chunk), 0
        tail = PART.pack(i, len(chunks), 0, len(c), whole, 0) + chunk
        f[4] = zlib.crc32(HEADER.pack(*f) + tail)
        out.append(HEADER.pack(*f) + tail)
    return out


class Store:
    def __init__(self, path):
        self.f = open(path, 'r+b')              # waveod makes it at its first start
        self.base = VFX_AT - FLASH_AT

    def slot(self, n):
        self.f.seek(self.base + SLOT * (n - 1))
        return self.f.read(SLOT)

    def put(self, n, data):
        """erase, then the first page last: a cut leaves an empty slot"""
        assert len(data) <= ROOM
        self.f.seek(self.base + SLOT * (n - 1))
        self.f.write(b'\xff' * SLOT)
        self.f.seek(self.base + SLOT * (n - 1) + 256)
        self.f.write(data[256:])
        self.f.seek(self.base + SLOT * (n - 1))
        self.f.write(data[:256])
        self.f.flush()

    def erase(self, n):
        self.f.seek(self.base + SLOT * (n - 1))
        self.f.write(b'\xff' * SLOT)
        self.f.flush()

    def info(self, n):
        """(kind, id, block, name, part, count) of a slot; kind: empty, whole, part, other"""
        s = self.slot(n)
        if s[:4] == b'\xff' * 4:
            return ('empty', 0, 0, '', 0, 0)
        magic, version, header, total, crc, target, abi, block, flags, eid, name = HEADER.unpack_from(s)
        if magic not in (b'VFX\0', b'VFXP') or total > ROOM or total < 64 or target.rstrip(b'\0') not in (t.encode() for t in TARGETS):
            return ('other', 0, 0, '', 0, 0)
        part = count = 0
        if magic == b'VFXP':
            part, count = s[64], s[65]
        return ('part' if magic == b'VFXP' else 'whole', eid, block, name.rstrip(b'\0').decode('latin1'), part, count)


def listing(st):
    for n in range(1, SLOTS + 1):
        kind, eid, block, name, part, count = st.info(n)
        if kind == 'empty':
            continue
        print('%3d  %-5s  0x%08X  %-7s  %s%s' % (n, kind, eid, BLOCKS[block] if block < 9 else '?', name,
                                                  '  part %d/%d' % (part + 1, count) if kind == 'part' else ''))


def drop(st, eid, block):
    for n in range(1, SLOTS + 1):
        kind, i, b, *_ = st.info(n)
        if kind in ('whole', 'part') and i == eid and b == block:
            st.erase(n)


def install(st, path):
    c = container_of(path)
    magic, version, header, total, crc, target, abi, block, flags, eid, name = HEADER.unpack_from(c)
    if total != len(c) or target.rstrip(b'\0') not in (t.encode() for t in TARGETS):
        raise SystemExit('%s: the container is not for %s' % (path, TARGET))
    drop(st, eid, block)
    pieces = [c] if len(c) <= ROOM else parts_of(c)
    free = [n for n in range(1, SLOTS + 1) if st.info(n)[0] == 'empty']
    if len(free) < len(pieces):
        raise SystemExit('%s: needs %d slots, %d free' % (path, len(pieces), len(free)))
    for n, p in zip(free, pieces):
        st.put(n, p)
    print('%s: %s in slot%s %s' % (path, name.rstrip(b'\0').decode(), 's' if len(pieces) > 1 else '',
                                   ','.join(map(str, free[:len(pieces)]))))


def main(argv):
    global TARGET, TARGETS
    if '--desktop' in argv:
        argv = [a for a in argv if a != '--desktop']
        TARGET, TARGETS = DESKTOP, (DESKTOP,)
    if len(argv) < 3:
        print(__doc__)
        return 2
    st = Store(argv[1])
    if argv[2] == '--list':
        listing(st)
    elif argv[2] == '--remove':
        eid = int(argv[3], 16)
        for n in range(1, SLOTS + 1):
            kind, i, *_ = st.info(n)
            if kind in ('whole', 'part') and i == eid:
                st.erase(n)
    else:
        for path in argv[2:]:
            install(st, path)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
