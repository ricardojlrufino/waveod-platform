"""Disassemble ranges of a flat Thumb image (the bootloader dump), with the literal of each pc-relative load.

    .local/venv/bin/python tools/gp150/disasm_flat.py DUMP.bin 60002a60:60002b00 [...]      (--base 0x60000000)
"""
import argparse
import struct

from capstone import Cs, CS_ARCH_ARM, CS_MODE_MCLASS, CS_MODE_THUMB


def main():
    p = argparse.ArgumentParser()
    p.add_argument('image')
    p.add_argument('ranges', nargs='+')
    p.add_argument('--base', type=lambda s: int(s, 0), default=0x60000000)
    a = p.parse_args()
    with open(a.image, 'rb') as f:
        d = f.read()
    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB | CS_MODE_MCLASS)
    for r in a.ranges:
        at, end = (int(x, 16) for x in r.split(':'))
        print('=== %x' % at)
        while at < end:
            i = next(md.disasm(d[at - a.base:at - a.base + 4], at), None)
            if i is None:
                at += 2
                continue
            lit = ''
            if i.mnemonic.startswith('ldr') and '[pc, #' in i.op_str:
                off = int(i.op_str.split('#')[1].rstrip(']'), 0)
                lit = ' ; =%#x' % struct.unpack_from('<I', d, ((at + 4) & ~3) + off - a.base)[0]
            print('%x %s %s%s' % (at, i.mnemonic, i.op_str, lit))
            at += i.size


if __name__ == '__main__':
    main()
