#!/usr/bin/env python3
"""Static translation of a GP-150 effect module (Thumb-2 + VFPv5, linked for the pedal's windows) into AArch64.

The module is not rewritten: it runs in an "arena", a private mapping (not committed until touched) of ARENA bytes in
which every ARM address A is at arena + A, so the windows keep the addresses the module was linked for and no constant
has to be found and moved. The ARM registers live in AArch64 registers:

    r0-r12   x0-x12 (w forms: 32-bit arithmetic)            sp  w28, an arena address
    lr       x30, the real return address (bl / ret are native). A lr that goes to memory is stored as the offset from the
             start of the translated code (x26) and made an address again on the way back
    arena    x27;  x16 x17 w13-w15 are the translator's own scratch
    d0-d15   v0-v15 (d view); s(2n) / s(2n+1) are the lanes 0 / 1 of v(n): the overlay is the ARM one, so a float written
             to an S register is inserted into its lane (a plain scalar write would clear the other one). v16-v31: scratch

Every memory access is `[x27, wN, uxtw]`: an address wraps at 32 bits, as the ARM's does.

Flags are the ARM's NZCV (add / sub / cmp / fcmp give the same). A logical instruction that sets flags (ands, movs, lsls ...)
leaves C and V at 0 in AArch64 where the ARM keeps or shifts them: a module that reads C or V after one is refused
(Unsupported), not guessed.
"""
import re
import struct

from capstone import CS_ARCH_ARM, CS_MODE_MCLASS, CS_MODE_THUMB, Cs

ARENA = 0x82000000                      # the highest window (SDRAM, 0x81b8e000 + its size) ends below it
SCRATCH = 0x20010000                    # io / aux / knobs / args in DTCM (as core.emu)
STACK_SP = 0x20000000 - 0x100

CC = ['', 'eq', 'ne', 'hs', 'lo', 'mi', 'pl', 'vs', 'vc', 'hi', 'ls', 'ge', 'lt', 'gt', 'le', '']
INV = dict(eq='ne', ne='eq', hs='lo', lo='hs', cs='lo', cc='hs', mi='pl', pl='mi', vs='vc', vc='vs', hi='ls', ls='hi',
           ge='lt', lt='ge', gt='le', le='gt')
USES_CV = {'hs', 'lo', 'cs', 'cc', 'hi', 'ls', 'vs', 'vc', 'ge', 'lt', 'gt', 'le'}
SIZE_OF = {'ldr': 'ldr', 'ldrb': 'ldrb', 'ldrh': 'ldrh', 'ldrsb': 'ldrsb', 'ldrsh': 'ldrsh',
           'str': 'str', 'strb': 'strb', 'strh': 'strh'}


class Unsupported(Exception):
    pass


def split_ops(s):
    """'r0, [r1, #4]!, {r2, r3}' -> ['r0', '[r1, #4]!', '{r2, r3}']"""
    out, depth, cur = [], 0, ''
    for ch in s:
        if ch in '[{':
            depth += 1
        elif ch in ']}':
            depth -= 1
        if ch == ',' and depth == 0:
            out.append(cur.strip())
            cur = ''
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def num(s):
    return int(s.strip().lstrip('#'), 0)


def canon(s):
    return {'ip': 'r12', 'fp': 'r11', 'sl': 'r10', 'sb': 'r9'}.get(s, s)


def is_reg(s):
    return re.fullmatch(r'r\d+|sp|lr|pc|ip|fp|sl|sb', s) is not None


def is_fp(s):
    return re.fullmatch(r'[sd]\d+', s) is not None


def reglist(s):
    """'{r4, r5, lr}' / '{d8-d15}' -> ['r4', 'r5', 'lr']"""
    out = []
    for it in s.strip('{}').split(','):
        it = canon(it.strip())
        if '-' in it:
            a, b = it.split('-')
            k = a[0]
            out += ['%s%d' % (k, n) for n in range(int(a[1:]), int(b[1:]) + 1)]
        elif it:
            out.append(it)
    return out


class Xlate:
    def __init__(self, name, code, base, init, process):
        self.name, self.code, self.base = name, code, base
        self.init, self.process = init & ~1, process & ~1
        self.md = Cs(CS_ARCH_ARM, CS_MODE_THUMB | CS_MODE_MCLASS)
        self.md.detail = True
        self.ins = {}                   # address -> capstone instruction
        self.tables = {}                # address of a tbb / tbh -> (table address, entry size, targets)
        self.out = []
        self.nlab = 0
        self.last_flag = None           # what set the flags last: 'arith', 'logic', 'fp' (None = unknown)
        self.logic_at = None

    # ------------------------------------------------------------------ discovery
    def discover(self):
        todo = [self.init, self.process]
        while todo:
            a = todo.pop() & ~1
            if a in self.ins:
                continue
            o = a - self.base
            if not 0 <= o < len(self.code):
                raise Unsupported('branch outside the code: %#x' % a)
            for i in self.md.disasm(self.code[o:], a):
                if i.address in self.ins:
                    break
                self.ins[i.address] = i
                m, ops, cond = self.parts(i)
                if m in ('b', 'bl', 'cbz', 'cbnz'):
                    t = [x for x in ops if x.startswith('#')]
                    if not t:
                        raise Unsupported('indirect branch at %#x: %s %s' % (i.address, i.mnemonic, i.op_str))
                    todo.append(num(t[-1]) & ~1)
                if m in ('tbb', 'tbh'):
                    self.table(i, todo)
                    break
                if m == 'b' and not cond:
                    break
                if m == 'bx':
                    if ops != ['lr']:
                        raise Unsupported('bx %s at %#x' % (ops, i.address))
                    if not cond:
                        break
                if m in ('pop', 'ldm', 'ldmia', 'ldmdb') and 'pc' in i.op_str and not cond:
                    break
                if m in ('ldr', 'mov', 'add') and ops and ops[0] == 'pc':
                    raise Unsupported('write to pc at %#x' % i.address)
        if self.init not in self.ins or self.process not in self.ins:
            raise Unsupported('entry points')

    def table(self, i, todo):
        n = None
        b = i.address - 2
        for _ in range(8):
            j = self.ins.get(b)
            if j is None:
                got = list(self.md.disasm(self.code[b - self.base:b - self.base + 4], b, 1))
                j = got[0] if got else None
            if j is not None and j.mnemonic.startswith('cmp') and '#' in j.op_str:
                n = num(j.op_str.split('#')[-1]) + 1
                break
            b -= 2
        if n is None:
            raise Unsupported('table size at %#x' % i.address)
        size = 1 if i.mnemonic.startswith('tbb') else 2
        tbl = i.address + 4
        ent = []
        for k in range(n):
            o = tbl - self.base + k * size
            v = int.from_bytes(self.code[o:o + size], 'little')
            ent.append(tbl + 2 * v)
        todo.extend(ent)
        idx = re.findall(r'r\d+|ip|lr|sp|sb|sl|fp', i.op_str)
        if not idx:
            raise Unsupported('tbb operand %r' % i.op_str)
        self.tables[i.address] = (tbl, size, ent, canon(idx[-1]))

    def parts(self, i):
        """(base mnemonic, operands, condition or None): the condition is the one the instruction waits for"""
        m = i.mnemonic
        suffix = ''
        if '.' in m:
            m, suffix = m.split('.', 1)
            suffix = '.' + suffix
        suffix = suffix.replace('.w', '').replace('.n', '')
        cond = None
        if i.cc not in (0, 15):
            cond = CC[i.cc]
            s = cond
            for cand in (s, {'hs': 'cs', 'lo': 'cc'}.get(s, s)):
                if m.endswith(cand) and len(m) > len(cand):
                    m = m[:-len(cand)]
                    break
        return m + suffix, split_ops(i.op_str), cond

    # ------------------------------------------------------------------ what the lr holds
    def lr_write(self, i):
        """None (the instruction leaves the lr alone), 'RET' (a return address restored from the stack) or 'DATA'"""
        m, ops, cond = self.parts(i)
        base = m.split('.')[0]
        if base == 'bl':
            return 'VOID'
        if base in ('pop', 'ldm', 'ldmia', 'ldmdb', 'ldmfd') and 'lr' in i.op_str.split('{')[-1]:
            b = ops[0].rstrip('!') if base != 'pop' else 'sp'
            return 'RET' if canon(b) == 'sp' else 'DATA'
        if base in ('ldr', 'ldrb', 'ldrh', 'ldrsb', 'ldrsh') and ops and canon(ops[0]) == 'lr':
            return 'RET' if base == 'ldr' and self.base_is_sp(ops) else 'DATA'
        if base in ('push', 'str', 'strb', 'strh', 'strd', 'stm', 'stmdb', 'stmia', 'cmp', 'cmn', 'tst', 'b', 'bx', 'cbz',
                    'cbnz', 'vstr', 'vldr', 'vpush', 'vpop') or base.startswith('v') or base in ('nop',) or \
                (base.startswith('it') and len(base) <= 5):
            return None
        if base in ('ldrd',) and 'lr' in ops[:2]:
            return 'DATA'
        if ops and canon(ops[0]) == 'lr':
            return 'DATA'
        return None

    def succ(self, a, i):
        m, ops, cond = self.parts(i)
        base = m.split('.')[0]
        nxt = a + i.size
        if base == 'b':
            t = num(ops[-1]) & ~1
            return [t] + ([nxt] if cond else [])
        if base in ('cbz', 'cbnz'):
            return [num(ops[-1]) & ~1, nxt]
        if base == 'bx':
            return [nxt] if cond else []
        if base in ('tbb', 'tbh'):
            return list(self.tables[a][2])
        if base in ('pop', 'ldm', 'ldmia', 'ldmdb') and 'pc' in i.op_str:
            return [nxt] if cond else []
        return [nxt]

    def lr_kinds(self):
        """the kinds the lr can have before each instruction: {'RET'}, {'DATA'}, {'VOID'} or a mix"""
        state = {a: set() for a in self.ins}
        work = []
        entries = {self.init, self.process}
        for a, i in self.ins.items():
            if self.parts(i)[0].split('.')[0] == 'bl':
                entries.add(num(self.parts(i)[1][-1]) & ~1)
        for a in entries:
            state[a].add('RET')
            work.append(a)
        while work:
            a = work.pop()
            i = self.ins[a]
            w = self.lr_write(i)
            out = set(state[a]) if w is None else {w}
            if self.parts(i)[0].split('.')[0] == 'bl':
                out = {'VOID'}
            for t in self.succ(a, i):
                if t in state and not out <= state[t]:
                    state[t] |= out
                    work.append(t)
        self.lr_state = state

    # ------------------------------------------------------------------ small helpers
    def e(self, line):
        self.out.append('\t' + line)

    def new_label(self):
        self.nlab += 1
        return '.Lt%d' % self.nlab

    def lab(self, a):
        return 'L%x' % a

    def rsrc(self, r, tmp='w13'):
        """a register read as a w name. The lr holds the return address (x30; read as an offset from the code, to be stored)
        or data (w25), as the analysis of lr_kinds says for this instruction"""
        r = canon(r)
        if r == 'lr':
            k = self.lr_in
            if k == {'RET'}:
                self.e('sub %s, w30, w26' % tmp)
                return tmp
            if 'DATA' in k:                         # a path that did not write it cannot be one that reads it as data
                return 'w25'
            raise Unsupported('lr read while it is %s at %#x' % (sorted(k), self.cur_addr))
        if r == 'sp':
            return 'w28'
        if r == 'pc':                               # a Thumb instruction reads its own address + 4
            self.mov32(tmp, self.cur_addr + 4)
            return tmp
        return 'w' + r[1:]

    def rdst(self, r, tmp='w13', restore=False):
        """restore: the value is a return address coming back from the stack (the lr stays the return address)"""
        r = canon(r)
        if r == 'lr':
            return tmp if restore else 'w25'
        if r == 'sp':
            return 'w28'
        if r == 'pc':
            raise Unsupported('pc as a destination')
        return 'w' + r[1:]

    def rdone(self, r, tmp='w13', restore=False):
        if canon(r) == 'lr' and restore:
            self.e('add x30, x26, %s, uxtw' % tmp)

    def mov32(self, reg, v):
        v &= 0xffffffff
        lo, hi = v & 0xffff, v >> 16
        if hi == 0:
            self.e('movz %s, #%d' % (reg, lo))
        elif lo == 0:
            self.e('movz %s, #%d, lsl #16' % (reg, hi))
        elif hi == 0xffff:
            self.e('movn %s, #%d' % (reg, lo ^ 0xffff))
        else:
            self.e('movz %s, #%d' % (reg, lo))
            self.e('movk %s, #%d, lsl #16' % (reg, hi))

    def imm_reg(self, v, tmp='w17'):
        self.mov32(tmp, v)
        return tmp

    def op2(self, items, allow_ror_arith=True, tmp='w17', tmp2='w14'):
        """the flexible operand: ('imm', value) or ('reg', 'wM' [shifted text], text)"""
        if len(items) == 1:
            s = items[0]
            if s.startswith('#'):
                return ('imm', num(s))
            return ('reg', self.rsrc(s, tmp2), '')
        reg, sh = items[0], items[1]
        mo = re.fullmatch(r'(lsl|lsr|asr|ror|rrx)\s*(#?-?\w+)?', sh)
        if not mo:
            raise Unsupported('shift %r' % sh)
        kind, amt = mo.group(1), mo.group(2)
        if kind == 'rrx':
            raise Unsupported('rrx')
        if not amt.startswith('#'):
            raise Unsupported('shift by a register in an operand')
        n = num(amt)
        w = self.rsrc(reg, tmp2)
        if kind == 'lsr' and n == 32 or kind == 'asr' and n == 32:
            if kind == 'lsr':
                self.e('mov %s, #0' % tmp)
                return ('reg', tmp, '')
            n = 31
        return ('reg', w, ', %s #%d' % (kind, n))

    # ------------------------------------------------------------------ conditional wrapper
    def emit_one(self, i):
        m, ops, cond = self.parts(i)
        if m.startswith('it') and len(m) <= 5 and set(m[2:]) <= set('te'):
            return
        if m == 'nop':
            return
        flags_before = len(self.out)
        if cond and not (m == 'b'):
            skip = self.new_label()
            self.e('b.%s %s' % (INV[cond], skip))
            self.body(i, m, ops, cond)
            self.out.append(skip + ':')
        else:
            self.body(i, m, ops, cond)

    # ------------------------------------------------------------------ the instruction bodies
    def body(self, i, m, ops, cond):
        base = m.split('.')[0]
        suffix = m[len(base):]
        s = base.endswith('s') and i.update_flags and base not in ('cmp', 'cmn', 'tst', 'teq')
        stem = base[:-1] if s and base[:-1] in INT3 | MOVES | SHIFTS | {'mul', 'mvn', 'bic', 'rsb', 'adc', 'sbc', 'orn'} else base
        if base in ('b',):
            return self.branch(i, ops, cond)
        if base == 'bl':
            self.e('bl %s' % self.lab(num(ops[0]) & ~1))
            return
        if base == 'bx':
            if self.lr_in != {'RET'}:
                raise Unsupported('bx lr while lr is %s at %#x' % (sorted(self.lr_in), self.cur_addr))
            self.e('ret')
            return
        if base in ('cbz', 'cbnz'):
            self.e('%s %s, %s' % (base, self.rsrc(ops[0]), self.lab(num(ops[1]) & ~1)))
            return
        if base in ('tbb', 'tbh'):
            return self.tbl(i)
        if base in ('push', 'pop'):
            return self.pushpop(base, ops)
        if base in ('stm', 'stmia', 'stmdb', 'ldm', 'ldmia', 'ldmdb', 'stmea', 'ldmfd', 'stmfd', 'ldmea'):
            return self.ldmstm(base, ops)
        if base in SIZE_OF:
            return self.ldst(base, ops)
        if base in ('ldrd', 'strd'):
            return self.ldstd(base, ops)
        if base.startswith('v'):
            return self.vfp(i, base, suffix, ops, cond)
        if base in ('movw', 'movt'):
            d = self.rdst(ops[0])
            v = num(ops[1])
            if base == 'movw':
                self.mov32(d, v)
            else:
                self.e('movk %s, #%d, lsl #16' % (d, v))
            return
        if base == 'adr':
            d = self.rdst(ops[0])
            self.mov32(d, ((self.cur_addr + 4) & ~3) + num(ops[1]))
            return
        if base in ('addw', 'subw'):
            d = self.rdst(ops[0])
            if canon(ops[1]) == 'pc':
                self.mov32('w17', (self.cur_addr + 4) & ~3)
                n = 'w17'
            else:
                n = self.rsrc(ops[1])
            self.e('%s %s, %s, #%d' % (base[:3], d, n, num(ops[2])))
            self.rdone(ops[0])
            return
        if stem in ('cmp', 'cmn', 'tst', 'teq') or base in ('cmp', 'cmn', 'tst', 'teq'):
            return self.compare(base, ops)
        if stem in MOVES:
            return self.move(stem, s, ops)
        if stem in SHIFTS:
            return self.shift(stem, s, ops)
        if stem in INT3 or stem in ('rsb', 'adc', 'sbc', 'bic', 'orn'):
            return self.alu(stem, s, ops)
        if stem in ('mul', 'mla', 'mls', 'umull', 'smull', 'sdiv', 'udiv'):
            return self.mul(stem, s, ops)
        if base in ('ubfx', 'sbfx', 'bfc', 'bfi', 'clz', 'uxtb', 'uxth', 'sxtb', 'sxth', 'rev', 'rbit'):
            return self.bits(base, ops)
        raise Unsupported('%s %s' % (i.mnemonic, i.op_str))

    def branch(self, i, ops, cond):
        t = self.lab(num(ops[-1]) & ~1)
        self.e(('b.%s %s' % (cond, t)) if cond else 'b %s' % t)

    def tbl(self, i):
        tbl, size, ent, idx = self.tables[i.address]
        lab = '.Ltbl%x' % i.address
        w = self.rsrc(idx)
        self.e('adr x17, %s' % lab)
        self.e('ldrsw x16, [x17, %s, uxtw #2]' % w)
        self.e('add x16, x16, x17')
        self.e('br x16')
        self.out.append('\t.balign 4')
        self.out.append(lab + ':')
        for t in ent:
            self.out.append('\t.word %s - %s' % (self.lab(t), lab))

    # ---- integer data processing
    def src_op2(self, items, kind):
        """items: the operands after the (first) source; returns the text of the last operand for an A64 instruction"""
        o = self.op2(items)
        if o[0] == 'imm':
            v = o[1] & 0xffffffff
            if kind in ('add', 'sub') and 0 <= o[1] <= 4095:
                return '#%d' % o[1]
            return self.imm_reg(v)
        return o[1] + o[2]

    def alu(self, stem, s, ops):
        if len(ops) == 2:
            ops = [ops[0], ops[0]] + ops[1:]
        rd, rn = ops[0], ops[1]
        d = self.rdst(rd)
        n = self.rsrc(rn, 'w15')
        a64 = {'add': 'add', 'sub': 'sub', 'and': 'and', 'orr': 'orr', 'eor': 'eor', 'adc': 'adc', 'sbc': 'sbc',
               'bic': 'bic', 'orn': 'orn'}.get(stem)
        if stem == 'rsb':
            o = self.op2(ops[2:])
            if o[0] == 'imm':
                if o[1] == 0:
                    x = 'wzr'
                else:
                    x = self.imm_reg(o[1])
            else:
                x = o[1]
                if o[2]:
                    self.e('mov w17, %s%s' % (o[1], o[2]) if False else self.shifted('w17', o[1], o[2]))
                    x = 'w17'
            self.e('sub%s %s, %s, %s' % ('s' if s else '', d, x, n))
            self.rdone(rd)
            return
        o = self.op2(ops[2:])
        if o[0] == 'imm':
            v = o[1]
            if stem in ('add', 'sub') and 0 <= v <= 4095:
                t = '#%d' % v
            elif stem in ('add', 'sub') and -4095 <= v < 0:
                stem = 'sub' if stem == 'add' else 'add'
                a64 = stem
                t = '#%d' % -v
            else:
                t = self.imm_reg(v & 0xffffffff)
        else:
            t = o[1] + o[2]
            if o[2] and 'ror' in o[2] and stem in ('add', 'sub', 'adc', 'sbc'):
                self.e(self.shifted('w17', o[1], o[2]))
                t = 'w17'
        flagops = stem in ('and', 'bic', 'add', 'sub', 'adc', 'sbc')
        self.e('%s%s %s, %s, %s' % (a64, 's' if s and flagops else '', d, n, t))
        if s and stem in ('and', 'bic'):
            self.logic_flags()
        elif s and not flagops:
            self.e('tst %s, %s' % (d, d))
            self.logic_flags()
        self.rdone(rd)

    def shifted(self, dst, w, sh):
        mo = re.fullmatch(r', (lsl|lsr|asr|ror) #(\d+)', sh)
        return '%s %s, %s, #%s' % (mo.group(1), dst, w, mo.group(2))

    def logic_flags(self, forbid=None):
        self.logic_at = len(self.out)
        self.logic_forbid = USES_CV if forbid is None else forbid

    def move(self, stem, s, ops):
        rd = ops[0]
        d = self.rdst(rd)
        if stem == 'mvn':
            o = self.op2(ops[1:])
            if o[0] == 'imm':
                self.mov32(d, ~o[1])
            else:
                self.e('mvn %s, %s%s' % (d, o[1], o[2]))
        else:
            o = self.op2(ops[1:])
            if o[0] == 'imm':
                self.mov32(d, o[1])
            elif o[2]:
                self.e(self.shifted(d, o[1], o[2]))
            elif canon(ops[1]) == 'lr':
                self.e('mov %s, %s' % (d, o[1]))
            else:
                self.e('mov %s, %s' % (d, o[1]))
        if s:
            self.e('tst %s, %s' % (d, d))
            self.logic_flags()
        self.rdone(rd)

    def shift(self, stem, s, ops):
        if len(ops) == 2:
            ops = [ops[0], ops[0], ops[1]]
        rd, rn, amt = ops
        d = self.rdst(rd)
        n = self.rsrc(rn, 'w15')
        if amt.startswith('#'):
            k = num(amt)
            if k == 0:
                self.e('mov %s, %s' % (d, n))
            elif k >= 32:
                if stem == 'asr':
                    self.e('asr %s, %s, #31' % (d, n))
                else:
                    self.e('mov %s, #0' % d)
            elif stem == 'lsl' and s:
                # C = the last bit shifted out: add the value shifted by k - 1 to itself (the carry is bit 31 of it)
                self.e('lsl w17, %s, #%d' % (n, k - 1))
                self.e('adds %s, w17, w17' % d)
                self.logic_flags({'vs', 'vc', 'ge', 'lt', 'gt', 'le'})
                self.rdone(rd)
                return
            else:
                self.e('%s %s, %s, #%d' % (stem, d, n, k))
        else:
            self.e('%s %s, %s, %s' % (stem, d, n, self.rsrc(amt, 'w14')))
        if s:
            self.e('tst %s, %s' % (d, d))
            self.logic_flags()
        self.rdone(rd)

    def compare(self, base, ops):
        n = self.rsrc(ops[0], 'w15')
        o = self.op2(ops[1:])
        if base == 'cmp':
            if o[0] == 'imm':
                if 0 <= o[1] <= 4095:
                    self.e('cmp %s, #%d' % (n, o[1]))
                elif -4095 <= o[1] < 0:
                    self.e('cmn %s, #%d' % (n, -o[1]))
                else:
                    self.e('cmp %s, %s' % (n, self.imm_reg(o[1])))
            else:
                self.e('cmp %s, %s%s' % (n, o[1], o[2]))
        elif base == 'cmn':
            if o[0] == 'imm' and 0 <= o[1] <= 4095:
                self.e('cmn %s, #%d' % (n, o[1]))
            elif o[0] == 'imm':
                self.e('cmn %s, %s' % (n, self.imm_reg(o[1])))
            else:
                self.e('cmn %s, %s%s' % (n, o[1], o[2]))
        else:                                       # tst, teq
            x = self.imm_reg(o[1]) if o[0] == 'imm' else o[1] + o[2]
            if base == 'tst':
                self.e('tst %s, %s' % (n, x))
            else:
                self.e('eor w17, %s, %s' % (n, x))
                self.e('tst w17, w17')
            self.logic_flags()

    def mul(self, stem, s, ops):
        if stem in ('umull', 'smull'):
            lo, hi, n, m = ops
            self.e('%s x17, %s, %s' % (stem, self.rsrc(n), self.rsrc(m, 'w14')))
            dl, dh = self.rdst(lo), self.rdst(hi, 'w14')
            self.e('lsr x16, x17, #32')
            self.e('mov %s, w17' % dl)
            self.e('mov %s, w16' % dh)
            return
        if stem in ('sdiv', 'udiv'):
            if len(ops) == 2:
                ops = [ops[0], ops[0], ops[1]]
            d = self.rdst(ops[0])
            self.e('%s %s, %s, %s' % (stem, d, self.rsrc(ops[1], 'w15'), self.rsrc(ops[2], 'w14')))
            return
        if len(ops) == 2:
            ops = [ops[0], ops[1], ops[0]]
        d = self.rdst(ops[0])
        n, m = self.rsrc(ops[1], 'w15'), self.rsrc(ops[2], 'w14')
        if stem == 'mul':
            self.e('mul %s, %s, %s' % (d, n, m))
        elif stem == 'mla':
            self.e('madd %s, %s, %s, %s' % (d, n, m, self.rsrc(ops[3], 'w13')))
        else:
            self.e('msub %s, %s, %s, %s' % (d, n, m, self.rsrc(ops[3], 'w13')))
        if s:
            self.e('tst %s, %s' % (d, d))
            self.logic_flags()

    def bits(self, base, ops):
        d = self.rdst(ops[0])
        if base in ('ubfx', 'sbfx'):
            self.e('%s %s, %s, #%d, #%d' % (base, d, self.rsrc(ops[1]), num(ops[2]), num(ops[3])))
        elif base == 'bfc':
            self.e('bfc %s, #%d, #%d' % (d, num(ops[1]), num(ops[2])))
        elif base == 'bfi':
            self.e('bfi %s, %s, #%d, #%d' % (d, self.rsrc(ops[1]), num(ops[2]), num(ops[3])))
        elif len(ops) > 2:
            raise Unsupported('rotated extend')
        else:
            self.e('%s %s, %s' % ({'rev': 'rev', 'rbit': 'rbit'}.get(base, base), d, self.rsrc(ops[1])))

    # ---- addresses and memory
    def parse_mem(self, ops, k):
        """ops[k] is '[...]' (plus a post-index in ops[k+1]): returns (ea w name, after, consumed) where `after` are the
        lines to emit after the access (a write-back)"""
        t = ops[k]
        wb = t.endswith('!')
        t = t.rstrip('!')
        inner = split_ops(t.strip('[]'))
        base = canon(inner[0])
        post = None
        if k + 1 < len(ops) and not ops[k + 1].startswith('['):
            post = ops[k + 1]
        if base == 'pc':
            off = num(inner[1]) if len(inner) > 1 else 0
            if len(inner) > 1 and inner[1] == '#-0':
                off = 0
            a = ((self.cur_addr + 4) & ~3) + off
            self.mov32('w16', a)
            return 'w16', [], 1
        b = self.rsrc(base, 'w13')
        if len(inner) == 1 and post is None:
            return b, [], 1
        if post is not None:
            if post.startswith('#'):
                v = num(post)
                after = ['%s %s, %s, #%d' % ('add' if v >= 0 else 'sub', b, b, abs(v))] if abs(v) <= 4095 else \
                    ['movz w17, #%d' % (v & 0xffff), 'movk w17, #%d, lsl #16' % ((v & 0xffffffff) >> 16), 'add %s, %s, w17' % (b, b)]
            else:
                neg = post.startswith('-')
                after = ['%s %s, %s, %s' % ('sub' if neg else 'add', b, b, self.rsrc(post.lstrip('-')))]
            return b, after, 2
        ea = 'w16'
        if inner[1].startswith('#'):
            v = num(inner[1])
            if v == 0:
                ea = b
            elif abs(v) <= 4095:
                self.e('%s w16, %s, #%d' % ('add' if v > 0 else 'sub', b, abs(v)))
            else:
                self.mov32('w17', v)
                self.e('add w16, %s, w17' % b)
        else:
            neg = inner[1].startswith('-')
            r = inner[1].lstrip('-')
            sh = ''
            if len(inner) > 2:
                mo = re.fullmatch(r'lsl #(\d+)', inner[2])
                if not mo:
                    raise Unsupported('index shift %r' % inner[2])
                sh = ', lsl #%s' % mo.group(1)
            self.e('%s w16, %s, %s%s' % ('sub' if neg else 'add', b, self.rsrc(r, 'w14'), sh))
        after = []
        if wb:
            after = ['mov %s, w16' % b] if ea == 'w16' else []
        return ea, after, 1

    def ldst(self, base, ops):
        rt = ops[0]
        ea, after, _ = self.parse_mem(ops, 1)
        mem = '[x27, %s, uxtw]' % ea
        if base.startswith('ldr'):
            restore = canon(rt) == 'lr' and self.base_is_sp(ops)
            d = self.rdst(rt, restore=restore)
            self.e('%s %s, %s' % (base, d, mem))
            self.rdone(rt, restore=restore)
        else:
            self.e('%s %s, %s' % (base, self.rsrc(rt, 'w15'), mem))
        for l in after:
            self.e(l)

    def base_is_sp(self, ops):
        for o in ops[1:]:
            if o.startswith('['):
                return canon(split_ops(o.rstrip('!').strip('[]'))[0]) == 'sp'
        return False

    def ldstd(self, base, ops):
        ea, after, _ = self.parse_mem(ops, 2)
        self.e('add x17, x27, %s, uxtw' % ea)
        if base == 'strd':
            self.e('stp %s, %s, [x17]' % (self.rsrc(ops[0], 'w15'), self.rsrc(ops[1], 'w14')))
        else:
            self.e('ldp %s, %s, [x17]' % (self.rdst(ops[0]), self.rdst(ops[1])))
        for l in after:
            self.e(l)

    def pushpop(self, base, ops):
        regs = reglist(ops[0])
        n = len(regs)
        if base == 'push':
            self.e('sub w28, w28, #%d' % (4 * n))
            self.e('add x17, x27, w28, uxtw')
            self.store_list(regs)
        else:
            self.e('add x17, x27, w28, uxtw')
            self.load_list(regs)
            self.e('add w28, w28, #%d' % (4 * n))
            if 'pc' in regs:
                self.e('ret')

    def store_list(self, regs):
        for k, r in enumerate(regs):
            self.e('str %s, [x17, #%d]' % (self.rsrc(r, 'w15'), 4 * k))

    def load_list(self, regs, restore=True):
        for k, r in enumerate(regs):
            if r == 'pc':
                self.e('ldr w13, [x17, #%d]' % (4 * k))
                self.e('add x30, x26, w13, uxtw')
            else:
                self.e('ldr %s, [x17, #%d]' % (self.rdst(r, restore=restore), 4 * k))
                self.rdone(r, restore=restore)

    def ldmstm(self, base, ops):
        wb = ops[0].endswith('!')
        rn = canon(ops[0].rstrip('!'))
        regs = reglist(ops[1])
        n = len(regs)
        b = self.rsrc(rn, 'w13')
        db = base.endswith('db') or base in ('ldmea', 'stmfd')
        if db:
            self.e('sub w16, %s, #%d' % (b, 4 * n))
        else:
            self.e('mov w16, %s' % b)
        self.e('add x17, x27, w16, uxtw')
        if base.startswith('st'):
            self.store_list(regs)
        else:
            self.load_list(regs, restore=rn == 'sp')
            if 'pc' in regs:
                if wb:
                    self.e('%s %s, %s, #%d' % ('sub' if db else 'add', b, b, 4 * n))
                self.e('ret')
                return
        if wb and rn not in regs:
            self.e('%s %s, %s, #%d' % ('sub' if db else 'add', b, b, 4 * n))

    # ---- VFP
    def fsrc(self, r, t):
        k, n = r[0], int(r[1:])
        if k == 'd':
            return 'd%d' % n
        if n % 2 == 0:
            return 's%d' % (n // 2)
        self.e('mov s%d, v%d.s[1]' % (t, n // 2))
        return 's%d' % t

    def fdst(self, r, t):
        """(register to write, finish): an S write goes to the scratch t and is inserted in its lane"""
        k, n = r[0], int(r[1:])
        if k == 'd':
            return 'd%d' % n, None
        return 's%d' % t, 'mov v%d.s[%d], v%d.s[0]' % (n // 2, n % 2, t)

    def fdone(self, fin):
        if fin:
            self.e(fin)

    def fea(self, ops, k):
        return self.parse_mem(ops, k)

    def vfp(self, i, base, suffix, ops, cond):
        t = suffix.lstrip('.')
        dbl = t.endswith('f64') and base not in ('vcvt',)
        S = 16
        bin3 = {'vadd': 'fadd', 'vsub': 'fsub', 'vmul': 'fmul', 'vdiv': 'fdiv', 'vnmul': 'fnmul', 'vmaxnm': 'fmaxnm',
                'vminnm': 'fminnm'}
        un2 = {'vabs': 'fabs', 'vneg': 'fneg', 'vsqrt': 'fsqrt', 'vrintz': 'frintz', 'vrinta': 'frinta',
               'vrintm': 'frintm', 'vrintp': 'frintp', 'vrintn': 'frintn', 'vrintx': 'frintx', 'vrintr': 'frinti'}
        fused = {'vfma': 'fmadd', 'vfms': 'fmsub', 'vfnma': 'fnmadd', 'vfnms': 'fnmsub'}
        if base in bin3:
            d, fin = self.fdst(ops[0], S)
            a, b = self.fsrc(ops[1], 17), self.fsrc(ops[2], 18)
            self.e('%s %s, %s, %s' % (bin3[base], d, a, b))
            return self.fdone(fin)
        if base in un2:
            d, fin = self.fdst(ops[0], S)
            self.e('%s %s, %s' % (un2[base], d, self.fsrc(ops[1], 17)))
            return self.fdone(fin)
        if base in fused:
            d, fin = self.fdst(ops[0], S)
            acc = self.fsrc(ops[0], 19)
            self.e('%s %s, %s, %s, %s' % (fused[base], d, self.fsrc(ops[1], 17), self.fsrc(ops[2], 18), acc))
            return self.fdone(fin)
        if base in ('vmla', 'vmls', 'vnmla', 'vnmls'):
            # not fused: the product is rounded first
            p = 'd20' if t.endswith('f64') else 's20'
            self.e('fmul %s, %s, %s' % (p, self.fsrc(ops[1], 17), self.fsrc(ops[2], 18)))
            acc = self.fsrc(ops[0], 19)
            d, fin = self.fdst(ops[0], S)
            if base == 'vmla':
                self.e('fadd %s, %s, %s' % (d, acc, p))
            elif base == 'vmls':
                self.e('fsub %s, %s, %s' % (d, acc, p))
            elif base == 'vnmla':
                self.e('fadd %s, %s, %s' % (d, acc, p))
                self.e('fneg %s, %s' % (d, d))
            else:
                self.e('fsub %s, %s, %s' % (d, p, acc))
            return self.fdone(fin)
        if base in ('vcmp', 'vcmpe'):
            a = self.fsrc(ops[0], 17)
            op = 'fcmpe' if base == 'vcmpe' else 'fcmp'
            live = self.apsr_live_after(i)
            if live:
                self.e('mrs x23, nzcv')             # the compare's result goes to the FPSCR, not to the integer flags
            if ops[1].startswith('#'):
                self.e('%s %s, #0.0' % (op, a))
            else:
                self.e('%s %s, %s' % (op, a, self.fsrc(ops[1], 18)))
            self.e('mrs x24, nzcv')
            if live:
                self.e('msr nzcv, x23')
            return
        if base == 'vmrs':
            if ops[0].lower() not in ('apsr_nzcv',):
                raise Unsupported('vmrs %s' % ops)
            self.e('msr nzcv, x24')
            return
        if base.startswith('vsel'):
            c = base[4:]
            d, fin = self.fdst(ops[0], S)
            self.e('fcsel %s, %s, %s, %s' % (d, self.fsrc(ops[1], 17), self.fsrc(ops[2], 18), c))
            return self.fdone(fin)
        if base == 'vmov':
            return self.vmov(t, ops)
        if base in ('vldr', 'vstr'):
            return self.vldr(base, ops)
        if base in ('vpush', 'vpop', 'vldmia', 'vstmia', 'vldmdb', 'vstmdb', 'vldm', 'vstm'):
            return self.vmulti(base, ops)
        if base.startswith('vcvt'):
            return self.vcvt(base, t, ops)
        raise Unsupported('%s %s' % (i.mnemonic, i.op_str))

    def apsr_live_after(self, i):
        """may the integer flags be read after this instruction before something writes them? (looks ahead in line)"""
        p = i.address + i.size
        for _ in range(10):
            j = self.ins.get(p)
            if j is None:
                return True
            m, ops, cond = self.parts(j)
            base = m.split('.')[0]
            if base == 'vmrs':
                return False
            if base.startswith('vsel') or base.rstrip('s') in ('adc', 'sbc'):   # these read the integer flags
                return True
            if cond or base in ('b', 'bx', 'bl', 'cbz', 'cbnz', 'tbb', 'tbh', 'pop') or base.startswith('it'):
                return True
            if base in ('cmp', 'cmn') or (j.update_flags and base.rstrip('s') in ('add', 'sub', 'adc', 'sbc', 'rsb')):
                return False
            p += j.size
        return True

    def vmov(self, t, ops):
        a, b = ops[0], ops[1]
        if len(ops) == 2 and is_fp(a) and b.startswith('#'):
            d, fin = self.fdst(a, 16)
            self.e('fmov %s, #%r' % (d, float(b[1:])))
            return self.fdone(fin)
        if len(ops) == 2 and is_fp(a) and is_fp(b):
            d, fin = self.fdst(a, 16)
            self.e('fmov %s, %s' % (d, self.fsrc(b, 17)))
            return self.fdone(fin)
        if len(ops) == 2 and is_fp(a):                      # core -> s
            if a[0] == 'd':
                raise Unsupported('vmov d, r')
            n = int(a[1:])
            self.e('mov v%d.s[%d], %s' % (n // 2, n % 2, self.rsrc(b, 'w15')))
            return
        if len(ops) == 2 and is_fp(b):                      # s -> core
            if b[0] == 'd':
                raise Unsupported('vmov r, d')
            n = int(b[1:])
            d = self.rdst(a)
            self.e('mov %s, v%d.s[%d]' % (d, n // 2, n % 2))
            self.rdone(a)
            return
        if len(ops) == 3 and is_fp(ops[0]) and ops[0][0] == 'd':        # d <- r, r
            n = int(ops[0][1:])
            self.e('mov v%d.s[0], %s' % (n, self.rsrc(ops[1], 'w15')))
            self.e('mov v%d.s[1], %s' % (n, self.rsrc(ops[2], 'w14')))
            return
        if len(ops) == 3 and is_fp(ops[2]) and ops[2][0] == 'd':        # r, r <- d
            n = int(ops[2][1:])
            d0, d1 = self.rdst(ops[0]), self.rdst(ops[1], 'w14')
            self.e('mov %s, v%d.s[0]' % (d0, n))
            self.e('mov %s, v%d.s[1]' % (d1, n))
            return
        raise Unsupported('vmov %s' % ops)

    def vldr(self, base, ops):
        ea, after, _ = self.parse_mem(ops, 1)
        mem = '[x27, %s, uxtw]' % ea
        r = ops[0]
        if base == 'vldr':
            d, fin = self.fdst(r, 16)
            self.e('ldr %s, %s' % (d, mem))
            self.fdone(fin)
        else:
            self.e('str %s, %s' % (self.fsrc(r, 16), mem))
        for l in after:
            self.e(l)

    def vmulti(self, base, ops):
        if base in ('vpush', 'vpop'):
            regs, rn, wb, push = reglist(ops[0]), 'sp', True, base == 'vpush'
        else:
            wb = ops[0].endswith('!')
            rn = canon(ops[0].rstrip('!'))
            regs = reglist(ops[1])
            push = base.startswith('vst')
        db = base.endswith('db') or base == 'vpush'
        size = 8 if regs[0][0] == 'd' else 4
        total = size * len(regs)
        b = self.rsrc(rn, 'w13')
        if db:
            self.e('sub w16, %s, #%d' % (b, total))
        else:
            self.e('mov w16, %s' % b)
        self.e('add x17, x27, w16, uxtw')
        k, off = 0, 0
        while k < len(regs):
            r = regs[k]
            n = int(r[1:])
            if r[0] == 'd' or (n % 2 == 0 and k + 1 < len(regs) and regs[k + 1] == 's%d' % (n + 1)):
                dn = n if r[0] == 'd' else n // 2
                self.e('%s d%d, [x17, #%d]' % ('str' if push else 'ldr', dn, off))
                step = 1 if r[0] == 'd' else 2
                off += 8
                k += step
            else:
                if push:
                    self.e('str %s, [x17, #%d]' % (self.fsrc(r, 16), off))
                else:
                    self.e('ldr s16, [x17, #%d]' % off)
                    self.e('mov v%d.s[%d], v16.s[0]' % (n // 2, n % 2))
                off += 4
                k += 1
        if wb:
            if base in ('vpush',) or (db and wb):
                self.e('sub %s, %s, #%d' % (b, b, total) if rn != 'sp' or base == 'vpush' or db else '')
            else:
                self.e('add %s, %s, #%d' % (b, b, total))

    def vcvt(self, base, t, ops):
        dst_t, src_t = t.split('.') if '.' in t else (None, None)
        S = 16
        a, b = ops[0], ops[1]
        if base == 'vcvtp':
            d, fin = self.fdst(a, S)
            self.e('fcvtps %s, %s' % (d, self.fsrc(b, 17)))
            return self.fdone(fin)
        if (dst_t, src_t) == ('f32', 'f64') or (dst_t, src_t) == ('f64', 'f32'):
            d, fin = self.fdst(a, S)
            self.e('fcvt %s, %s' % (d, self.fsrc(b, 17)))
            return self.fdone(fin)
        isint = {'s32': 'fcvtzs', 'u32': 'fcvtzu'}
        tofloat = {'s32': 'scvtf', 'u32': 'ucvtf'}
        if dst_t in isint and src_t in ('f32', 'f64'):
            d, fin = self.fdst(a, S)
            if src_t == 'f32':
                self.e('%s %s, %s' % (isint[dst_t], d, self.fsrc(b, 17)))
            else:
                self.e('%s w17, %s' % (isint[dst_t], self.fsrc(b, 17)))
                self.e('fmov %s, w17' % d)
            return self.fdone(fin)
        if src_t in tofloat and dst_t in ('f32', 'f64'):
            d, fin = self.fdst(a, S)
            if dst_t == 'f32':
                self.e('%s %s, %s' % (tofloat[src_t], d, self.fsrc(b, 17)))
            else:
                self.e('fmov w17, %s' % self.fsrc(b, 17))
                self.e('%s %s, w17' % (tofloat[src_t], d))
            return self.fdone(fin)
        raise Unsupported('vcvt.%s %s' % (t, ops))

    # ------------------------------------------------------------------ the whole module
    def translate(self):
        self.discover()
        self.lr_kinds()
        order = sorted(self.ins)
        for a in order:
            i = self.ins[a]
            self.cur_addr = a
            self.lr_in = self.lr_state[a]
            self.out.append('%s:' % self.lab(a))
            before = len(self.out)
            try:
                self.emit_one(i)
            except Unsupported as ex:
                raise Unsupported('%s [%#x: %s %s]' % (ex, a, i.mnemonic, i.op_str))
            self.check_flags(order, a, i, before)
        return self.out

    def check_flags(self, order, a, i, before):
        """a flag-setting logical instruction followed by a use of C or V (in the next conditional ones) is refused"""
        if self.logic_at is None or self.logic_at < before - 1:
            return
        self.logic_at = None
        p = a + i.size
        for _ in range(12):
            j = self.ins.get(p)
            if j is None:
                return
            m, ops, cond = self.parts(j)
            if cond and cond in self.logic_forbid:
                raise Unsupported('C/V read after a logical flag-setting instruction at %#x' % a)
            if j.update_flags or m.startswith(('cmp', 'cmn', 'tst', 'vcmp', 'teq')):
                if not (cond):
                    return
            if m in ('b', 'bx', 'bl') and not cond:
                return
            p += j.size


MOVES = {'mov', 'mvn'}
SHIFTS = {'lsl', 'lsr', 'asr', 'ror'}
INT3 = {'add', 'sub', 'and', 'orr', 'eor'}


# ---------------------------------------------------------------------------------------------------------- the image
FRAME = 192
SAVE = """\
	stp x29, x30, [sp, #-%d]!
	stp x19, x20, [sp, #16]
	stp x21, x22, [sp, #32]
	stp x23, x24, [sp, #48]
	stp x26, x27, [sp, #64]
	stp x28, x25, [sp, #80]
	stp d8, d9, [sp, #96]
	stp d10, d11, [sp, #112]
	stp d12, d13, [sp, #128]
	stp d14, d15, [sp, #144]
""" % FRAME
RESTORE = """\
	ldp d14, d15, [sp, #144]
	ldp d12, d13, [sp, #128]
	ldp d10, d11, [sp, #112]
	ldp d8, d9, [sp, #96]
	ldp x28, x25, [sp, #80]
	ldp x26, x27, [sp, #64]
	ldp x23, x24, [sp, #48]
	ldp x21, x22, [sp, #32]
	ldp x19, x20, [sp, #16]
	ldp x29, x30, [sp], #%d
	ret
""" % FRAME


def movc(reg, v):
    """a 32-bit constant in a w / x register (text)"""
    lo, hi = v & 0xffff, (v & 0xffffffff) >> 16
    if not hi:
        return '\tmovz %s, #%d\n' % (reg, lo)
    return '\tmovz %s, #%d\n\tmovk %s, #%d, lsl #16\n' % (reg, lo, reg, hi)


def thunks(x, code_at, sram_at, code_len, const_len):
    """Init and Process of the image. The arena is the loader's own mapping (record flag 2, memsz = ARENA): the image sits at
    its start, below every address a module uses, and a64_free gives all of it back"""
    t = []
    t.append('i_base:\n\tb i_init\n\tb i_proc\n')
    # Init(const float *knobs, const uint32_t *beat_ms)
    t.append('i_init:\n' + SAVE)
    t.append('\tmov x19, x0\n\tmov x20, x1\n\tadr x27, i_base\n')
    for blob, at, ln in (('d_code', code_at, code_len), ('d_const', sram_at, const_len)):
        if ln:
            t.append('\tadr x2, %s\n' % blob + movc('x4', at) + '\tadd x3, x27, x4\n' + movc('x5', (ln + 7) & ~7) +
                     '1:\tldr x6, [x2], #8\n\tstr x6, [x3], #8\n\tsubs x5, x5, #8\n\tb.hi 1b\n')
    t.append(movc('x4', SCRATCH) + '\tadd x4, x27, x4\n')
    t.append('\tmov x5, #15\n\tmov x10, #0x1000\n\tadd x7, x4, x10\n\tmov x6, x19\n2:\tldr w9, [x6], #4\n\tstr w9, [x7], #4\n\tsubs x5, x5, #1\n\tb.ne 2b\n')
    t.append('\tldr w9, [x20]\n\tmov x10, #0x1100\n\tadd x7, x4, x10\n\tstr w9, [x7]\n\tstr wzr, [x7, #4]\n')
    t.append('\tadr x26, i_base\n' + movc('w28', STACK_SP) + movc('w0', SCRATCH + 0x1000) + movc('w1', SCRATCH + 0x1100))
    t.append('\tbl %s\n' % x.lab(x.init) + RESTORE)
    # Process(io, frames, knobs, aux, enabled, beat_ms, extra)
    t.append('i_proc:\n' + SAVE)
    t.append('\tmov x19, x0\n\tand x20, x1, #0xffff\n\tmov x21, x2\n\tmov x22, x3\n\tmov x23, x4\n\tmov x24, x5\n')
    t.append('\tadr x27, i_base\n')
    t.append(movc('x4', SCRATCH) + '\tadd x4, x27, x4\n\tlsl x5, x20, #3\n')
    t.append('\tcbz x5, 5f\n\tmov x6, x19\n\tmov x7, x4\n\tmov x8, x5\n1:\tldr x9, [x6], #8\n\tstr x9, [x7], #8\n\tsubs x8, x8, #8\n\tb.hi 1b\n')
    t.append('\tcmp x22, #0\n\tcsel x6, x22, x19, ne\n\tmov x10, #0x400\n\tadd x7, x4, x10\n\tmov x8, x5\n2:\tldr x9, [x6], #8\n\tstr x9, [x7], #8\n\tsubs x8, x8, #8\n\tb.hi 2b\n5:\n')
    t.append('\tmov x5, #15\n\tmov x10, #0x1000\n\tadd x7, x4, x10\n\tmov x6, x21\n3:\tldr w9, [x6], #4\n\tstr w9, [x7], #4\n\tsubs x5, x5, #1\n\tb.ne 3b\n')
    t.append('\tldr w9, [x24]\n\tmov x10, #0x1100\n\tadd x7, x4, x10\n\tstr w9, [x7]\n\tstr wzr, [x7, #4]\n\tldrb w9, [x23]\n\tmov x10, #0x1200\n\tadd x7, x4, x10\n\tstr w9, [x7]\n')
    t.append('\tadr x26, i_base\n' + movc('w28', STACK_SP) + '\tadd x8, x27, w28, uxtw\n' + movc('w9', SCRATCH + 0x1200) + '\tstr w9, [x8]\n' +
             movc('w9', SCRATCH + 0x1100) + '\tstr w9, [x8, #4]\n' + movc('w9', SCRATCH + 0x1104) + '\tstr w9, [x8, #8]\n')
    t.append(movc('w0', SCRATCH) + '\tmov w1, w20\n' + movc('w2', SCRATCH + 0x1000) + movc('w3', SCRATCH + 0x400))
    t.append('\tbl %s\n' % x.lab(x.process))
    t.append(movc('x4', SCRATCH) + '\tadd x4, x27, x4\n\tlsl x5, x20, #3\n\tcbz x5, 9f\n\tmov x6, x4\n\tmov x7, x19\n4:\tldr x9, [x6], #8\n\tstr x9, [x7], #8\n\tsubs x5, x5, #8\n\tb.hi 4b\n')
    t.append('9:\n' + RESTORE)
    return ''.join(t)


def render(name, code, base, init, process, const=b'', sram_at=0, outdir='.', tag='m'):
    """the assembly of a module (and the files it includes) in `outdir`"""
    import os
    x = Xlate(name, code, base, init, process)
    body = x.translate()
    with open(os.path.join(outdir, tag + '.code'), 'wb') as f:
        f.write(code + b'\0' * (-len(code) & 7))
    with open(os.path.join(outdir, tag + '.const'), 'wb') as f:
        f.write(const + b'\0' * (-len(const) & 7))
    s = ['\t.text\n\t.balign 16\n']
    s.append(thunks(x, base, sram_at, len(code), len(const)))
    s.append('\n'.join(body) + '\n')
    s.append('\t.balign 16\nd_arena:\n\t.quad 0\n\t.quad 0\nd_code:\n\t.incbin "%s.code"\n\t.balign 8\nd_const:\n' % tag)
    if const:
        s.append('\t.incbin "%s.const"\n' % tag)
    s.append('\t.balign 16\ni_end:\n')
    return ''.join(s), x
