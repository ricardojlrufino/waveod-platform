"""The user's cabinet responses and NAM captures on a GP-150 running waveod, over USB MIDI (ui/gp150/gp_slots.h).

    .local/venv/bin/python tools/gp150/slots.py list
    .local/venv/bin/python tools/gp150/slots.py ir  SLOT FILE.wav [NAME]     SLOT 1..20
    .local/venv/bin/python tools/gp150/slots.py nam SLOT FILE.nam [NAME]     SLOT 1..20, A2-Lite models
    .local/venv/bin/python tools/gp150/slots.py del ir|nam SLOT
"""
import os
import struct
import sys

from core import cab, flash
from peek import GROUP, Pedal

SLOT_CMD = 0x0020
ERASE, WRITE, INFO = 0, 1, 2
IRS = 20
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def index(kind, number):
    if not 1 <= number <= 20:
        raise SystemExit('slot 1..20')
    return number - 1 + (IRS if kind == 'nam' else 0)


def message(slot, op, name=b'', data=b''):
    """the payload of a request"""
    out = struct.pack('<BBH', slot, op, len(data))
    return out + name[:15].ljust(16, b'\0') + data if op == WRITE else out


def contents(kind, path):
    if kind == 'ir':
        with open(path, 'rb') as f:
            return cab.from_wav(f.read())
    sys.path.insert(0, os.path.join(ROOT, 'studio'))
    from waveod_studio import nam
    return nam.capture(path)[0]


class Slots(Pedal):
    def ask(self, payload):
        """(status, header or None)"""
        body = struct.pack('<HHHH', GROUP, SLOT_CMD, SLOT_CMD, 2) + payload
        a = self.link.transact('slot', flash.message(body), SLOT_CMD, timeout=10.0, tries=1)[2]
        return a[4], (struct.unpack_from('<III16s', a, 8) if len(a) >= 36 else None)


def main(argv):
    if not argv:
        raise SystemExit(__doc__)
    if argv[0] == 'list':
        p = Slots()
        for kind in ('ir', 'nam'):
            for n in range(1, 21):
                status, h = p.ask(message(index(kind, n), INFO))
                if not status and h:
                    print('%-3s %2d  %s' % (kind, n, h[3].split(b'\0')[0].decode('latin1')))
    elif argv[0] == 'del' and len(argv) == 3:
        status, _ = Slots().ask(message(index(argv[1], int(argv[2])), ERASE))
        raise SystemExit(0 if not status else 'the pedal refused')
    elif argv[0] in ('ir', 'nam') and len(argv) in (3, 4):
        slot = index(argv[0], int(argv[1]))
        name = argv[3] if len(argv) == 4 else os.path.splitext(os.path.basename(argv[2]))[0]
        data = contents(argv[0], argv[2])
        status, _ = Slots().ask(message(slot, WRITE, name.encode('latin1', 'replace'), data))
        if status:
            raise SystemExit('the pedal refused')
        print('%s %s: %s' % (argv[0], argv[1], name))
    else:
        raise SystemExit(__doc__)


if __name__ == '__main__':
    main(sys.argv[1:])
