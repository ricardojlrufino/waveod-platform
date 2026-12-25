"""Proves src/engine/gp150/reloc.c on the factory library: each model, moved away from the windows it was linked for,
gives the same output bit by bit as in them, and touches nothing outside its new windows. It builds reloc.c for the PC
(WAVEOD_HOST_CC, default clang-18) and runs every model in core.emu at several addresses and parameter values.

    .local/venv/bin/python tools/gp150/check_reloc.py [rounds] [--jobs N] [EFFECT.vfx ...]

With .vfx files it checks the effects in them (their gp150 build) in place of the library.
"""
import base64
import collections
import ctypes
import json
import multiprocessing
import os
import random
import struct
import subprocess
import sys
import tempfile

from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, arm_const as A

import paths
from core import cab, library
from core.app import Window
from core.emu import BLOCK, STOP, ModuleEmu, sine
from core.project import GP150

# where each round puts the code, OCRAM and SDRAM windows: free in the emulator. As the firmware places them (fx.c): the
# code and OCRAM windows keep their address within 1 KB, the SDRAM one within 64 KB (its movw / movt share the movt)
BASES = [(0x00010000, 0x20260000, 0x82000000), (0x00018400, 0x2026c800, 0x82a50000), (0x0000c800, 0x2025e400, 0x83010000)]
BLOCKS = 120


class Region(ctypes.Structure):
    _fields_ = [('src', ctypes.c_uint32), ('size', ctypes.c_uint32), ('to', ctypes.c_uint32)]


def build(folder):
    so = os.path.join(folder, 'reloc.so')
    subprocess.run([os.environ.get('WAVEOD_HOST_CC', 'clang-18'), '-shared', '-fPIC', '-O2', '-DWAVEOD_HOST', '-I',
                    os.path.join(paths.REPO, 'src'), '-I', os.path.join(paths.WAVEOD, 'src'), '-o', so, os.path.join(paths.REPO, 'src/engine/gp150/reloc.c')],
                   check=True)
    return so


def moved(w, base):
    return Window(w.menu, base[0] + (w.code & 0x3ff), w.code_cap, base[1] + (w.iram & 0x3ff), w.iram_size,
                  base[2] + (w.sram & 0xffff), w.sram_size)


def relocate(lib, entry, w, n, stats):
    """the entry as the firmware would leave it in the windows n"""
    regions = (Region * 3)((w.code, w.code_cap, n.code), (w.iram, w.iram_size, n.iram), (w.sram, w.sram_size, n.sram))

    src = ctypes.create_string_buffer(entry.code, len(entry.code))
    buf = ctypes.create_string_buffer(entry.code, len(entry.code))
    if lib.reloc_follow(src, len(entry.code), w.code, entry.init, entry.process):
        raise ValueError('its code cannot be followed')
    lib.reloc_words(buf, src, len(entry.code), regions)
    stats['words'] += sum(buf.raw[i:i + 4] != src.raw[i:i + 4] for i in range(0, len(entry.code) - 3, 4))
    if lib.reloc_movs(buf, src, len(entry.code), regions):
        raise ValueError('not relocatable at these windows')
    r = entry.__class__.__new__(entry.__class__)
    r.__dict__.update(entry.__dict__)
    r.code = buf.raw[:len(entry.code)]
    r.init, r.process = entry.init - w.code + n.code, entry.process - w.code + n.code
    return r


def emulator(entry, w, response, values):
    m = ModuleEmu(entry, w, measure=False)
    m.uc.reg_write(A.UC_ARM_REG_FPSCR, 0x03000000)
    if response is not None:
        cab.load(m, response)
    for i, v in values.items():
        m.slots[i] = v
    m.budget = 30_000_000                               # a module that does not return is a failure, not a hang
    return m


def drive(m):
    out = []
    m.init()
    for b in range(BLOCKS):
        x = sine(220, BLOCK, 0.5, b * BLOCK) if b < 20 or b % 50 < 5 else [0.0] * BLOCK
        left, right = m.process(x)
        out += left + right
    return struct.pack('<%df' % len(out), *out)


def outside(entry, w, response, values):
    """accesses and code fetches outside the windows (the code hook also makes Unicorn get IT blocks right here)"""
    m = emulator(entry, w, response, values)
    own = [(w.code, w.code_cap), (w.iram, w.iram_size), (w.sram, w.sram_size), (0x1fff0000, 0x10000),
           (0x20010000, 0x1300)]
    if response is not None:
        own.append((cab.BASE, 0x2200))
    bad = []

    def access(uc, kind, addr, size, value, ud):
        if not any(a <= addr < a + n for a, n in own):
            bad.append(hex(addr))

    def code(uc, addr, size, ud):
        if not w.code <= addr < w.code + w.code_cap and addr != STOP:
            bad.append('exec ' + hex(addr))

    m.uc.hook_add(UC_HOOK_CODE, code)
    m.uc.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, access)
    m.init()
    for b in range(3):
        m.process(sine(220, BLOCK, 0.5, b * BLOCK))
    return bad


def vfx_entry(path):
    """menu, entry of the gp150 build of a .vfx; None without one"""
    for b in json.load(open(path, encoding='utf-8'))['builds']:
        if b['target'] == 'gp150':
            c = base64.b64decode(b['binary']['data'])
            return (5, 0, 1, 2, 4, 7, 8, 9, 10)[c[34]], library.Entry(c[struct.unpack_from('<H', c, 6)[0]:])
    return None


def setup(so):
    global PROJECT, LIB, CABS, C
    PROJECT = GP150.open(paths.OFFICIAL)
    LIB = library.Library(PROJECT.fw.data('d'))
    CABS = cab.factory(PROJECT.fw)
    C = ctypes.CDLL(so)


def model(job):
    menu, k, rounds = job
    if isinstance(k, str):
        menu, e = vfx_entry(k)
        k = e.id
    else:
        e = LIB.menus[menu][k]
    w = PROJECT.window(menu)
    response = CABS[0][2] if menu == 6 else None
    rnd = random.Random(menu * 1000 + k)
    failures, stats = [], collections.Counter()
    for round_ in range(rounds):
        values = {}
        if round_:                                      # the first round: the defaults
            for p in e.params:
                steps = int(round((p.max - p.min) / p.step))
                values[p.idx] = p.min + p.step * rnd.choice([0, steps, rnd.randint(0, steps)])
        try:
            n = moved(w, BASES[round_ % len(BASES)])
            r = relocate(C, e, w, n, stats)
            same = drive(emulator(e, w, response, values)) == drive(emulator(r, n, response, values))
            try:
                bad = outside(r, n, response, values)
            except RuntimeError:                        # Unicorn's memory hooks break some modules where they were linked too
                try:
                    outside(e, w, response, values)
                except RuntimeError:
                    bad, stats['not watched'] = [], stats['not watched'] + 1
                else:
                    raise
            if not same or bad:
                failures.append('%s %s, round %d: %s%s' % (library.MENUS[menu], e.name, round_,
                                                           '' if same else 'output differs ', bad[:3]))
        except Exception as ex:
            failures.append('%s %s, round %d: %s' % (library.MENUS[menu], e.name, round_, str(ex)[:160]))
    return failures, stats


def main():
    args = sys.argv[1:]
    jobs = os.cpu_count() or 1
    if '--jobs' in args:
        i = args.index('--jobs')
        jobs = int(args[i + 1])
        del args[i:i + 2]
    files = [a for a in args if a.endswith('.vfx')]
    args = [a for a in args if a not in files]
    rounds = int(args[0]) if args else 4
    with tempfile.TemporaryDirectory() as folder:
        so = build(folder)
        setup(so)
        work = [(m, k, rounds) for m, k, e in LIB.entries() if e.category != 'None' and m != 3]
        if files:
            work = [(None, f, rounds) for f in files if vfx_entry(f)]
        failures, stats = [], collections.Counter()
        with multiprocessing.Pool(jobs, setup, (so,)) as pool:
            for f, s in pool.imap_unordered(model, work):
                failures += f
                stats += s
    print('%d models, %d rounds each: %d failures' % (len(work), rounds, len(failures)))
    print('literal words moved in the code:', stats['words'])
    if stats['not watched']:
        print('rounds whose memory accesses the emulator could not watch, moved or not:', stats['not watched'])
    for f in sorted(failures):
        print(' ', f)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
