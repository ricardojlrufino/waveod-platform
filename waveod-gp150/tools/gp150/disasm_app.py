"""Disassemble ranges of the V1.1.1 app as it sits in RAM (ITCM and SDRAM), or list who branches to an address.

    .local/venv/bin/python tools/gp150/disasm_app.py 4800:4870 [...]
    .local/venv/bin/python tools/gp150/disasm_app.py callers 8540 [...]

The official image is found by paths.py.
"""
import sys

from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB

from core.project import GP150                             # noqa: E402
from core.uiemu import UiEmu                               # noqa: E402
import paths                                               # noqa: E402

emu = UiEmu(GP150.open(paths.OFFICIAL))
md = Cs(CS_ARCH_ARM, CS_MODE_THUMB)


def word(a):
    return int.from_bytes(emu.uc.mem_read(a, 4), 'little')


def callers(targets):
    for base, n in ((0, 0x40000), (0x80000000, 0x180000)):
        blob = bytes(emu.uc.mem_read(base, n))
        for off in range(0, n - 4, 2):
            if blob[off + 1] & 0xf8 != 0xf0 or not blob[off + 3] & 0x80:
                continue
            i = next(md.disasm(blob[off:off + 4], base + off), None)
            if i and i.mnemonic in ('bl', 'b.w') and int(i.op_str.lstrip('#'), 0) in targets:
                print(hex(i.address), i.mnemonic, i.op_str)


def listing(a, b):
    print('---')
    for i in md.disasm(bytes(emu.uc.mem_read(a, b - a)), a):
        lit = ''
        if i.mnemonic.startswith('ldr') and '[pc, #' in i.op_str:
            lit = ' ; =%#x' % word(((i.address + 4) & ~3) + int(i.op_str.split('#')[1].rstrip(']'), 0))
        print('%x %s %s%s' % (i.address, i.mnemonic, i.op_str, lit))


if sys.argv[1] == 'callers':
    callers({int(x, 16) for x in sys.argv[2:]})
else:
    for r in sys.argv[1:]:
        listing(*(int(x, 16) for x in r.split(':')))
