#!/usr/bin/env python3
"""Finds where a translated module (a64xlate.py) first differs from the original: both run one Process block in unicorn,
and the registers are compared at every ARM instruction (the translation puts a label at each).
    python3 a64trace.py FIRMWARE.bin NAME WORKDIR [BLOCKS]"""
import math, os, re, struct, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.environ.get('GP150_DIR') or os.path.join(HERE, '..', '..', '..', 'waveod-gp150'), 'tools', 'gp150'))
sys.path.insert(0, HERE)
import a64xlate, a64check
from core.project import GP150
from core.emu import ModuleEmu, SCRATCH, STACK_TOP, MAP
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_INVALID, UC_HOOK_MEM_WRITE, UcError
from unicorn import arm_const as A, arm64_const as B64

fw, name, work = sys.argv[1:4]
nblocks = int(sys.argv[4]) if len(sys.argv) > 4 else 1
P = GP150.open(fw)
for mi, pos, e in P.library.entries():
    if e.name == name:
        break
w = P.windows[mi]
os.makedirs(work, exist_ok=True)
asm, x = a64xlate.render(e.name, e.code, w.code, e.init, e.process, e.const, w.sram, work, 'm')
open(work + '/m.s', 'w').write(asm)
r = a64check.sh_docker(work, 'aarch64-linux-gnu-as -o m.o m.s && aarch64-linux-gnu-objcopy -O binary -j .text m.o m.bin && aarch64-linux-gnu-nm m.o')
if r.returncode:
    raise SystemExit(r.stderr)
sym = {}
for l in r.stdout.splitlines():
    p = l.split()
    if len(p) == 3:
        sym[p[2]] = int(p[0], 16)
img = open(work + '/m.bin', 'rb').read()
arm_of = {}
for k, v in sorted(sym.items(), key=lambda kv: int(kv[0][1:], 16) if re.fullmatch(r'L[0-9a-f]+', kv[0]) else 0):
    if re.fullmatch(r'L[0-9a-f]+', k):
        arm_of.setdefault(v, []).append(int(k[1:], 16))

# the data of the run
L = [0.4 * math.sin(2 * math.pi * 196 * i / 48000) for i in range(64 * nblocks)]
R = [v * 0.7 for v in L]
slots = [p.default for p in e.params] + [0.0] * (15 - len(e.params))
em = ModuleEmu(e, w, None, measure=False)
em.slots = [0.0] * 15
for p in e.params:
    em.slots[p.idx] = p.default

def arm_state(uc):
    return [uc.reg_read(getattr(A, 'UC_ARM_REG_R%d' % i)) for i in range(13)] + [uc.reg_read(A.UC_ARM_REG_SP)] + \
           [uc.reg_read(getattr(A, 'UC_ARM_REG_S%d' % i)) for i in range(32)]

arm_trace = []
def arm_write(uc, access, addr, size, value, user):
    if 0x1fff0000 <= addr < 0x20000000:          # the stack holds return addresses, which differ by design
        return
    arm_trace.append(('w', addr, size, value & ((1 << (8 * size)) - 1)))
def arm_hook(uc, addr, size, user):
    arm_trace.append((addr | 1 if False else addr, arm_state(uc)))

# ARM side: Init, then the blocks
em.init()
h = em.uc.hook_add(UC_HOOK_CODE, arm_hook)
hw = em.uc.hook_add(UC_HOOK_MEM_WRITE, arm_write)
exp_out = []
for b in range(nblocks):
    arm_trace.append(('block', b))
    l, rr = em.process(L[b * 64:(b + 1) * 64], R[b * 64:(b + 1) * 64])
    exp_out += [v for p in zip(l, rr) for v in p]
em.uc.hook_del(h)

# A64 side
BASE = 0x400000000000
CODE = 0x500000000000
uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
for b, size in MAP:
    uc.mem_map(BASE + b, size)
uc.mem_map(CODE, (len(img) + 0xfff) & ~0xfff)
uc.mem_write(CODE, img)
uc.mem_write(BASE + w.code, e.code)
if e.const:
    uc.mem_write(BASE + w.sram, e.const)
uc.reg_write(B64.UC_ARM64_REG_CPACR_EL1, 0x300000)
uc.reg_write(B64.UC_ARM64_REG_X27, BASE)
uc.reg_write(B64.UC_ARM64_REG_X26, CODE)
STOP = CODE + 0x100000
uc.mem_map(STOP, 0x1000)
uc.mem_write(STOP, b'\x1f\x20\x03\xd5' * 4)

def a64_state(uc):
    st = []
    for i in range(13):
        st.append(uc.reg_read(getattr(B64, 'UC_ARM64_REG_X%d' % i)) & 0xffffffff)
    st.append(uc.reg_read(B64.UC_ARM64_REG_X28) & 0xffffffff)
    for i in range(16):
        q = uc.reg_read(getattr(B64, 'UC_ARM64_REG_Q%d' % i))
        st += [q & 0xffffffff, (q >> 32) & 0xffffffff]
    return st

a64_trace = []
def a64_write(uc, access, addr, size, value, user):
    if BASE + 0x1fff0000 <= addr < BASE + 0x20000000:
        return
    if BASE <= addr < BASE + 0x100000000:
        a64_trace.append(('w', addr - BASE, size, value & ((1 << (8 * size)) - 1)))
def a64_hook(uc, addr, size, user):
    for a in arm_of.get(addr - CODE, ()):
        a64_trace.append((a, a64_state(uc)))

def call(entry_arm, args, stack):
    uc.reg_write(B64.UC_ARM64_REG_X28, STACK_TOP - 0x100)
    for i, v in enumerate(stack):
        uc.mem_write(BASE + STACK_TOP - 0x100 + 4 * i, struct.pack('<I', v))
    for i, v in enumerate(args):
        uc.reg_write(getattr(B64, 'UC_ARM64_REG_X%d' % i), v)
    uc.reg_write(B64.UC_ARM64_REG_X30, STOP)
    try:
        uc.emu_start(CODE + sym['L%x' % entry_arm], STOP, count=20000000)
    except UcError as ex:
        raise SystemExit('a64 side faulted: %s at pc=%#x' % (ex, uc.reg_read(B64.UC_ARM64_REG_PC) - CODE))

kn, beat = SCRATCH + 0x1000, SCRATCH + 0x1100
uc.mem_write(BASE + kn, struct.pack('<15f', *em.slots))
uc.mem_write(BASE + beat, struct.pack('<IIII', 500, 0, 0, 0))
call(e.init & ~1, [kn, beat], [])
h = uc.hook_add(UC_HOOK_CODE, a64_hook)
hw = uc.hook_add(UC_HOOK_MEM_WRITE, a64_write)
got_out = []
io, aux, en = SCRATCH, SCRATCH + 0x400, SCRATCH + 0x1200
for b in range(nblocks):
    inter = [v for p in zip(L[b * 64:(b + 1) * 64], R[b * 64:(b + 1) * 64]) for v in p]
    uc.mem_write(BASE + io, struct.pack('<128f', *inter))
    uc.mem_write(BASE + aux, struct.pack('<128f', *inter))
    uc.mem_write(BASE + en, b'\x01\0\0\0')
    a64_trace.append(('block', b))
    call(e.process & ~1, [io, 64, kn, aux], [en, beat, beat + 4])
    got_out += struct.unpack('<128f', bytes(uc.mem_read(BASE + io, 512)))

names = ['r%d' % i for i in range(13)] + ['sp'] + ['s%d' % i for i in range(32)]
# the original does not report an instruction of an IT block that is skipped; the translation passes its label anyway
cond_at = {a for a, i in x.ins.items() if i.cc not in (0, 15)}
ia = ib = 0
steps = 0
last = None
while ia < len(arm_trace) and ib < len(a64_trace):
    pa, sa = arm_trace[ia][0], arm_trace[ia][1]
    pb, sb = a64_trace[ib][0], a64_trace[ib][1]
    if pa == 'block' or pb == 'block':
        if pa != pb:
            print('block marks differ at', ia, ib, pa, pb)
            break
        ia += 1; ib += 1
        continue
    if pa == 'w' or pb == 'w':
        if pa == 'w' and pb == 'w':
            if (sa, sb) != (sa, sb) or arm_trace[ia][1:] != a64_trace[ib][1:]:
                print('first different memory write (step %d, after %s): ARM %s, A64 %s' % (steps, hex(last) if last else None,
                      [hex(v) for v in arm_trace[ia][1:]], [hex(v) for v in a64_trace[ib][1:]]))
                break
            ia += 1; ib += 1
            continue
        print('write sequence differs at step %d (after %s): ARM %s, A64 %s' % (steps, hex(last) if last else None, arm_trace[ia][:4], a64_trace[ib][:4]))
        break
    if pa != pb and pb in cond_at:
        ib += 1
        continue
    if pa != pb:
        print('control flow differs at step %d: ARM at %#x, A64 at %#x' % (steps, pa, pb))
        break
    bad = [(names[i], hex(sa[i]), hex(sb[i])) for i in range(len(sa)) if sa[i] != sb[i]]
    if bad:
        prev = arm_trace[ia - 1][0] if ia else None
        print('first difference before executing %#x (previous instruction %s), step %d:' % (pa, hex(prev) if isinstance(prev, int) else prev, steps))
        for b in bad[:12]:
            print('  ', b)
        break
    last = pa
    ia += 1; ib += 1; steps += 1
else:
    print('the %d steps agree' % steps, '; lengths', len(arm_trace), len(a64_trace))
print('outputs equal:', exp_out == got_out)
