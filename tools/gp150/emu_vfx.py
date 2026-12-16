"""Installs .vfx effects into an emulated pedal running waveod, over its USB MIDI port as the computer does, restarts
it and checks that they are listed, described and play as the module does on its own (core.emu), alone and twice in
the chain (the second one moved to other memory).

    .local/venv/bin/python tools/gp150/emu_vfx.py IMAGE.bin ELF EFFECT.vfx ...
"""
import base64
import json
import os
import random
import struct
import sys
import zlib

import emu_usb
import paths
from core import flash, library
from core.emu import BLOCK, ModuleEmu, sine
from core.project import GP150
from emu_waveod import A, Pedal, Radio, symbols

BLOCK_MENU = (5, 0, 1, 2, 4, 7, 8, 9, 10)
ROOM, PART_ROOM, SLOTS = 7980, (7980 - 80) & ~3, 150
WRITE, READ = 0, 3


def container(path):
    for b in json.load(open(path, encoding='utf-8'))['builds']:
        if b['target'] == 'gp150':
            return base64.b64decode(b['binary']['data'])
    return None


def split(c):
    """a container as what goes into the slots: itself, or its parts"""
    if len(c) <= ROOM:
        return [c]
    chunks = [c[i:i + PART_ROOM] for i in range(0, len(c), PART_ROOM)]
    out = []
    for i, chunk in enumerate(chunks):
        p = bytearray(b'VFXP' + c[4:64] + bytes(16)) + chunk
        struct.pack_into('<HHII', p, 4, 1, 80, len(p), 0)
        struct.pack_into('<BBHII', p, 64, i, len(chunks), 0, len(c), struct.unpack_from('<I', c, 12)[0])
        struct.pack_into('<I', p, 12, zlib.crc32(p))
        out.append(bytes(p))
    return out


class Computer:
    def __init__(self, pedal, sym):
        self.p, self.sym, self.n = pedal, sym, 0
        self.host = emu_usb.Host(pedal, sym)
        self.host.enumerate()

    def ask(self, op, tag, data=b'', wait=400):
        """the answer's arguments, None without one"""
        self.n = self.n % 127 + 1
        body = struct.pack('<BBHHH', op, tag >> 12, tag, tag, len(data)) + data
        for f in flash.frames(self.n, flash.message(body)):
            self.host.send(f)
        parts, answer = b'', None
        for _ in range(wait // 20):
            self.host.receive()
            while 0xf7 in self.host.rx:
                end = self.host.rx.index(0xf7) + 1
                f = flash.parse_frame(bytes(self.host.rx[:end]))
                del self.host.rx[:end]
                parts = parts * (f['off'] > 0) + f['data'] if f['total'] else parts
                if f['total'] and len(parts) == f['total']:
                    assert parts[1] == flash.crc8(parts[4:])
                    if struct.unpack_from('<H', parts, 6)[0] == tag:
                        answer = parts[12:]
            if answer is not None or self.p.reset:
                break
            self.p.run(20, self.sym)
        return answer


def boot(image, sym, slots=None, held=0, radio=None):
    p = Pedal(image, slots=slots)
    p.radio = radio
    p.shift_down = held
    p.audio = False
    p.replace_clocks(sym)
    p.run(1500, sym)
    return p


class Phone:
    """the other side of the editor's channel over Bluetooth; `lose` of 100 packets do not arrive, the rest shuffled"""

    def __init__(self, pedal, sym):
        self.p, self.sym, self.n, self.r, self.ms = pedal, sym, 0, pedal.radio, 0
        pedal.shift_down = 1 << 1                          # the BT key
        pedal.run(100, sym)
        pedal.shift_down = 0
        pedal.run(100, sym)
        for status in (3, 1), (6, 7), (0x0b, 1):
            self.r.message(*status)
        pedal.run(300, sym)

    def write(self, tag, data, lose=0, rounds=12):
        """-> (rounds until the ACK or None, the answer's arguments)"""
        self.n = self.n % 127 + 1
        msg = flash.message(struct.pack('<BBHHH', WRITE, tag >> 12, tag, tag, len(data) + 4 & 0xffff) + data)
        got, answer, dice = None, None, random.Random(self.n)
        for k in range(rounds):
            ats = list(range(0, len(msg), 120))
            if lose:
                dice.shuffle(ats)
            for at in ats:
                if dice.randrange(100) < lose:
                    continue
                part = msg[at:at + 120]
                self.r.packet(self.r.seal(bytes([len(msg) & 127, len(msg) >> 7, at & 127, at >> 7, self.n, at // 120 & 127]) + part))
            del self.r.packets[:]
            quiet = 0
            while quiet < 2500:                            # ms without a packet to send: a write takes its time
                self.p.run(50, self.sym)
                quiet = 0 if self.r.say else quiet + 50
                for f in self.r.packets:
                    if not f[2] | f[3]:
                        got = got or (k + 1 if f[6] == self.n else None)
                    elif struct.unpack_from('<H', f, 8 + 6)[0] == tag:
                        answer = f[8 + 12:]
                if got and answer is not None or self.p.reset:
                    self.ms = quiet
                    return got, answer
        return got, answer


def bluetooth(image, sym, effects, check):
    p = boot(image, sym, radio=Radio())
    phone = Phone(p, sym)
    slot, rounds = 1, []
    picked = [next(c for _n, c in effects if len(c) <= ROOM)] + [c for _n, c in effects if len(c) > ROOM][:1]
    for lose in 0, 15:
        for c in picked:
            for part in split(c):
                got, answer = phone.write(0x1000, struct.pack('<HH', slot, 0) + part, lose)
                stored = p.slots()[(slot - 1) * 0x2000:][:len(part)] == part
                check('over Bluetooth, %d%% lost: %d bytes into slot %d' % (lose, len(part), slot),
                      got and answer == struct.pack('<HH', 0, slot) and stored, '%s rounds, %d ms after the last' % (got, phone.ms))
                rounds.append(got)
                slot += 1
    got, answer = phone.write(0x1000, struct.pack('<HH', slot, 0) + picked[0][:-4] + b'oops')
    check('over Bluetooth: a damaged one is refused', got and answer == struct.pack('<HH', 4, slot), str(answer))
    got, answer = phone.write(0x1000, struct.pack('<HH', slot, 0) + bytes(8200), rounds=1)
    check('over Bluetooth: one too large is not answered', got is None and answer is None and not p.reset)
    got, answer = phone.write(0x1002, b'VFXR')
    p.run(500, sym)
    check('over Bluetooth: the restart', got and p.reset)
    p = boot(image, sym, p.slots())
    n = p.uc.mem_read(sym['neffects'], 4)[0]
    check('over Bluetooth: there after it', n == len(picked), str(n))


def text(d, at):
    end = d.index(b'\0', at)
    return d[at:end].decode('latin1'), end + 1


def main(image_path, elf, files):
    image, sym, failures = open(image_path, 'rb').read(), symbols(elf), []

    def check(name, ok, detail=''):
        print('%-4s %s %s' % ('ok' if ok else 'FAIL', name, detail), flush=True)
        if not ok:
            failures.append(name)

    effects = [(os.path.basename(f), c) for f, c in ((f, container(f)) for f in files) if c]
    bluetooth(image, sym, effects, check)
    p = boot(image, sym)
    factory = bytes(p.uc.mem_read(sym['nmodels'], 12))
    pc = Computer(p, sym)
    hello = pc.ask(1, 0x1070, b'\1\0\0\0')
    if hello is None:
        hello = pc.ask(READ, 0x1070)
    check('in normal mode', hello is not None)
    info = pc.ask(READ, 0x1003, wait=3000)
    check('the pedal and 150 empty slots', info is not None and len(info) == 24 + 40 * SLOTS and info[4:10] == b'gp150\0'
          and all(struct.unpack_from('<H', info, 26 + 40 * i)[0] == 1 for i in range(SLOTS)))

    slot, where = 1, {}
    for name, c in effects:
        for part in split(c):
            got = pc.ask(WRITE, 0x1000, struct.pack('<HH', slot, 0) + part, wait=2000)
            if got != struct.pack('<HH', 0, slot):
                check('%s into slot %d' % (name, slot), False, str(got))
            where[slot] = c
            slot += 1
    check('%d effects written into %d slots' % (len(effects), slot - 1), not failures)
    check('nothing read the flash while it was busy', not p.read_while_busy, str(p.read_while_busy[:4]))
    check('only the slots were written', all(0xd80000 <= at for _c, at, _n in p.flash_ops))
    got = pc.ask(WRITE, 0x1000, struct.pack('<HH', 151, 0) + effects[0][1], wait=2000)
    check('no slot 151', got == struct.pack('<HH', 1, 151), str(got))
    got = pc.ask(WRITE, 0x1000, struct.pack('<HH', 150, 0) + effects[0][1][:-4] + b'oops', wait=2000)
    check('a damaged one is refused', got == struct.pack('<HH', 4, 150), str(got))
    info = pc.ask(READ, 0x1003, wait=3000)
    check('the slots say what they hold', all(
        struct.unpack_from('<I', info, 24 + 40 * (s - 1) + 8)[0] == struct.unpack_from('<I', c, 36)[0]
        and info[24 + 40 * (s - 1) + 12] == c[34] for s, c in where.items()))
    check('the lists are as they were until the restart', bytes(p.uc.mem_read(sym['nmodels'], 12)) == factory)
    check('a wrong key restarts nothing', pc.ask(WRITE, 0x1002, b'VFXX') is None and not p.reset)
    check('restart: answered', pc.ask(WRITE, 0x1002, b'VFXR') == bytes(4))
    p.run(500, sym)
    check('  and done, not into the update mode', p.reset and p.regs.get(0x400a4000, 0) != 0x5a5a5a5a)

    p = boot(image, sym, p.slots())
    check('it starts with them', not p.reset and p.uc.mem_read(sym['neffects'], 4)[0] == len(effects),
          '(%d)' % p.uc.mem_read(sym['neffects'], 4)[0])
    want = list(factory)
    for _n, c in effects:
        want[BLOCK_MENU[c[34]]] += 1
    now = list(p.uc.mem_read(sym['nmodels'], 12))
    check('and lists them with the factory\'s', now == want, str(now))

    q = boot(image, sym, p.slots(), held=1 << 5)
    check('turned on with BACK held: the factory\'s only', not q.reset and bytes(q.uc.mem_read(sym['nmodels'], 12)) == factory)
    pc = Computer(p, sym)
    pc.ask(READ, 0x1070)
    entries = {c: library.Entry(c[struct.unpack_from('<H', c, 6)[0]:]) for _n, c in effects}
    for b in range(9):
        own = {e.id: e for c, e in entries.items() if c[34] == b}
        head = pc.ask(READ, 0x1001, struct.pack('<BBH', b, 0, 999))
        count = struct.unpack_from('<H', head, 4)[0]
        ok, seen = len(head) == 8 and count == want[BLOCK_MENU[b]], set()
        for i in range(count - len(own) - 1, count):
            d = pc.ask(READ, 0x1001, struct.pack('<BBH', b, 0, i))
            new = i >= count - len(own)
            ok &= d is not None and d[1] == new and struct.unpack_from('<HH', d, 2) == (i, count)
            if not ok or not new:
                continue
            e = own[struct.unpack_from('<I', d, 8)[0]]
            seen.add(e.id)
            name, at = text(d, 16)
            category, at = text(d, at)
            ok &= (name, category, d[13], d[14]) == (e.name, e.category, e.cost, len(e.params))
            for q in e.params:
                pname, at = text(d, at)
                v = struct.unpack_from('<4fB', d, at)
                ok &= pname == q.name and v == struct.unpack('<4fB', struct.pack('<4fB', q.min, q.max, q.step, q.default, q.idx))
                at += 22
            ok &= at == len(d)
        check('block %d: %d effects, the last %d installed, described' % (b, count, len(own)), ok and seen == set(own))

    project = GP150.open(paths.OFFICIAL)
    io, aux = 0x20006000, 0x20006400                        # free in the DTCM, below no stack in use
    keep = bytes(p.uc.mem_read(io, 0x800))

    def knobs_at(b):
        return sym['knobs'] + 60 * b

    def twins(menu, pick):
        """blocks 0 and 1 of a menu, each with its model; their outputs against core.emu"""
        for b in range(12):
            p.call_args(sym['gp_fx_assign'], (b, 0xffffffff))
        bad = []
        for b, e in enumerate(pick):
            p.call_args(sym['gp_fx_assign'], (b, menu))
            base = sym['models'] + 4 * 250 * menu
            n = p.uc.mem_read(sym['nmodels'] + menu, 1)[0]
            ids = [struct.unpack('<I', p.uc.mem_read(struct.unpack('<I', p.uc.mem_read(base + 4 * i, 4))[0] + 0x34, 4))[0]
                   for i in range(n)]
            p.call_args(sym['gp_fx_enable'], (b, 1))
            p.call_args(sym['gp_fx_load'], (b, ids.index(e.id)))
            if not struct.unpack('<I', p.uc.mem_read(sym['process_at'] + 4 * b, 4))[0]:
                bad.append('%s not loaded in block %d' % (e.name, b))
        where = [struct.unpack('<I', p.uc.mem_read(sym['place'] + 12 * b, 4))[0] for b in range(len(pick))]
        refs = []
        for e in pick:
            m = ModuleEmu(e, project.window(menu), measure=False)
            m.uc.reg_write(A.UC_ARM_REG_FPSCR, 0x03000000)
            m.init()
            refs.append(m)
        for k in range(40):
            x = sine(220, BLOCK, 0.4, k * BLOCK)
            raw = struct.pack('<128f', *[v for s in x for v in (s, s)])
            for b, m in enumerate(refs):
                p.uc.mem_write(sym['order'], bytes([b]) + bytes(11))
                p.uc.mem_write(sym['norder'], b'\1')
                p.uc.mem_write(io, raw)
                p.uc.mem_write(aux, raw)
                p.call_args(sym['fx_process'], (io, aux))
                if bytes(p.uc.mem_read(io, 512)) != m.process_raw(raw):
                    bad.append('%s in block %d differs' % (pick[b].name, b))
        return bad, where

    for name, c in effects:
        e, menu = entries[c], BLOCK_MENU[c[34]]
        bad, where = twins(menu, [e, e])
        check('%s twice, at %#x and %#x: as core.emu' % (e.name, *where), not bad and where[0] != where[1], str(sorted(set(bad))))
    p.uc.mem_write(io, keep)
    print('%d failures' % len(failures))
    return 1 if failures else 0


if __name__ == '__main__':
    if len(sys.argv) < 4:
        raise SystemExit(__doc__)
    sys.exit(main(sys.argv[1], sys.argv[2], sys.argv[3:]))
