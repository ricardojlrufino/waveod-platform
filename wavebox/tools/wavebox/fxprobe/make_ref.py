"""Reference for fxprobe, from the project's emulator (tools/gp150/core): the library and cabinet sections of the
firmware as files, and for each model (and each cabinet) the output of a fixed signal, at the defaults and at random
knob values. As the firmware loads them: Init at the defaults, then the knobs; CAB IR reads them at Init.
    python make_ref.py OUTDIR [ROUNDS]          (venv with tools/gp150/requirements.txt; GP150_FIRMWARE=the .bin)
The output holds the manufacturer's data: it stays in .local, never in git."""
import multiprocessing
import os
import random
import struct
import sys

sys.path.insert(0, os.path.join(os.environ.get('GP150_DIR') or os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', '..', 'waveod-gp150'),
                                'tools', 'gp150'))
from unicorn import arm_const as A

import paths
from core import cab
from core.emu import BLOCK, ModuleEmu, sine
from core.project import GP150

BLOCKS = 120
MENU_NS, MENU_CAB = 3, 6


def signal(b):
    return sine(220, BLOCK, 0.5, b * BLOCK) if b < 20 or b % 50 < 5 else [0.0] * BLOCK


def setup():
    global PROJECT, CABS
    PROJECT = GP150.open(paths.OFFICIAL)
    CABS = cab.factory(PROJECT.fw)


def one(job):
    menu, k, round_ = job
    e = PROJECT.library.menus[menu][0 if menu == MENU_CAB else k]
    ident = k if menu == MENU_CAB else e.id
    rnd = random.Random(menu * 100000 + k * 10 + round_)
    values = {}
    if round_:
        for p in e.params:
            steps = int(round((p.max - p.min) / p.step))
            values[p.idx] = p.min + p.step * rnd.choice([0, steps, rnd.randint(0, steps)])
    slots = [0.0] * 15
    for p in e.params:
        slots[p.idx] = values.get(p.idx, p.default)
    try:
        m = ModuleEmu(e, PROJECT.window(menu), measure=False)
        m.uc.reg_write(A.UC_ARM_REG_FPSCR, 0x03000000)
        if menu == MENU_CAB:
            cab.load(m, CABS[k][2])
            m.slots = list(slots)
        m.budget = 30_000_000
        m.init()
        m.slots = list(slots)
        out = []
        for b in range(BLOCKS):
            x = signal(b)
            left, right = m.process(x)
            out += [v for pair in zip(left, right) for v in pair]
    except RuntimeError as ex:
        return None, '%d %s: %s' % (menu, e.name, str(ex)[:100])
    return struct.pack('<II15f', menu, ident, *slots) + struct.pack('<%df' % len(out), *out), None


def main():
    out = sys.argv[1]
    rounds = int(sys.argv[2]) if len(sys.argv) > 2 else 4
    os.makedirs(out, exist_ok=True)
    setup()
    for name, section in (('library.bin', 'd'), ('cabs.bin', 'e')):
        with open(os.path.join(out, name), 'wb') as f:
            f.write(PROJECT.fw.data(section))
    jobs = [(m, k, r) for m, k, e in PROJECT.library.entries()
            if e.category != 'None' and m not in (MENU_NS, MENU_CAB) for r in range(rounds)]
    jobs += [(MENU_CAB, k, r) for k in range(len(CABS)) for r in range(rounds if not k else 1)]
    records, skipped = [], []
    with multiprocessing.Pool(os.cpu_count(), setup) as pool:
        for record, error in pool.imap(one, jobs):
            records.append(record) if record else skipped.append(error)
    with open(os.path.join(out, 'ref.bin'), 'wb') as f:
        f.write(struct.pack('<4sII', b'FXR1', len(records), BLOCKS))
        for b in range(BLOCKS):
            f.write(struct.pack('<%df' % BLOCK, *signal(b)))
        f.write(b''.join(records))
    print('%d records, %d skipped' % (len(records), len(skipped)))
    for s in skipped:
        print(' ', s)


if __name__ == '__main__':
    main()
