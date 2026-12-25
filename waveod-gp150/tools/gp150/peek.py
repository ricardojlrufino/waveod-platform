"""Read and write the memory of a GP-150 running waveod, over USB MIDI (waveod board/gp150/midi_in.c; debugging only).

    .local/venv/bin/python tools/gp150/peek.py ELF SYMBOL|0xADDR [BYTES] [...]
    .local/venv/bin/python tools/gp150/peek.py --poke 0xADDR VALUE

A symbol is looked up in the ELF of the firmware that is on the pedal; its size comes from there too.
"""
import struct
import sys

from core import flash                                     # noqa: E402

GROUP, PEEK, POKE = 0x5756, 0x0010, 0x0011
STEP = 64


def symbols(path):
    """name -> (address, size)"""
    with open(path, 'rb') as f:
        e = f.read()
    shoff = struct.unpack_from('<I', e, 32)[0]
    shnum, = struct.unpack_from('<H', e, 48)
    secs = [struct.unpack_from('<10I', e, shoff + 40 * i) for i in range(shnum)]
    out = {}
    for s in (s for s in secs if s[1] == 2):
        names = secs[s[6]][4]
        for j in range(s[5] // 16):
            nm, value, size, info = struct.unpack_from('<IIIB', e, s[4] + 16 * j)
            out[e[names + nm:e.index(b'\0', names + nm)].decode()] = (value & ~1 if info & 0xf == 2 else value, size)
    return out


class Pedal:
    def __init__(self):
        if flash.pedal_usb() != flash.PID_NORMAL or not flash.pedal_rawmidi():
            raise SystemExit('pedal not found (it must be running waveod, not the update mode)')
        self.link = flash.Link(flash.pedal_rawmidi())
        if not self.link.sync():
            raise SystemExit('the pedal does not answer')

    def _ask(self, cmd, args):
        body = struct.pack('<HHHH', GROUP, cmd, cmd, 2) + args
        answer = self.link.transact('peek', flash.message(body), PEEK)[2]
        return answer[8:]

    def read(self, addr, n):
        out = b''
        while len(out) < n:
            step = min(STEP, n - len(out))
            out += self._ask(PEEK, struct.pack('<IH', addr + len(out), step))
        return out

    def poke(self, addr, value):
        return struct.unpack('<I', self._ask(POKE, struct.pack('<II', addr, value & 0xffffffff)))[0]

    def word(self, addr):
        return struct.unpack('<I', self.read(addr, 4))[0]


def show(name, addr, data):
    print('%s @ %#010x (%d bytes)' % (name, addr, len(data)))
    if not len(data) % 4 and len(data) <= 64:
        print('  ' + ' '.join('%08x' % w for w in struct.unpack('<%dI' % (len(data) // 4), data)))
    else:
        for i in range(0, len(data), 16):
            print('  %04x  %s' % (i, data[i:i + 16].hex(' ')))


def main(argv):
    if argv[:1] == ['--poke']:
        p = Pedal()
        print('%#010x' % p.poke(int(argv[1], 0), int(argv[2], 0)))
        return 0
    sym = symbols(argv[0])
    asked, args = [], argv[1:]
    while args:
        name = args.pop(0)
        addr, size = (int(name, 0), 4) if name.startswith('0x') else sym[name]
        if args and args[0].isdigit():
            size = int(args.pop(0))
        asked.append((name, addr, size))
    p = Pedal()
    try:
        for name, addr, size in asked:
            show(name, addr, p.read(addr, size))
    finally:
        p.link.close()
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
