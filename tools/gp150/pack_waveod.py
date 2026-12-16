"""Pack a waveod GP-150 ELF into an update image: only the application section (b) of BASE changes.

    .local/venv/bin/python tools/gp150/pack_waveod.py BASE.bin ELF OUT.bin

Section b starts with the header the bootloader reads at flash 0x38000: ff x 8 (the update program writes the
valid mark there), "V111", 0, then (flash address, size, load address) of the ITCM image and of the SDRAM image.
The section keeps the length it has in BASE (padded with 0xff), so the update program erases and writes exactly
what it does for BASE; docs/gp150/port_notes.md.
"""
import struct
import sys

from core import htfw                                      # noqa: E402

APP_FLASH, HEADER = 0x38000, 0x28
ITCM_LIMIT, SDRAM, SDRAM_LIMIT = 0x40000, 0x80000000, 0x80200000     # gp150.ld; the original copies 5 MB there


def elf_images(path):
    with open(path, 'rb') as f:
        e = f.read()
    if e[:5] != b'\x7fELF\x01':
        raise SystemExit('%s: not an ELF32 file' % path)
    phoff, = struct.unpack_from('<I', e, 28)
    phnum, = struct.unpack_from('<H', e, 44)
    images = {0: bytearray(), SDRAM: bytearray()}
    for i in range(phnum):
        typ, off, _va, pa, size = struct.unpack_from('<5I', e, phoff + 32 * i)
        if typ != 1 or not size:
            continue
        if pa + size <= ITCM_LIMIT:
            base = 0
        elif SDRAM <= pa and pa + size <= SDRAM_LIMIT:
            base = SDRAM
        else:
            raise SystemExit('load segment %#x..%#x is outside the ITCM and SDRAM images' % (pa, pa + size))
        img = images[base]
        img.extend(b'\0' * max(0, pa - base + size - len(img)))
        img[pa - base:pa - base + size] = e[off:off + size]
    itcm, sdram = bytes(images[0]), bytes(images[SDRAM])
    sp, reset = struct.unpack_from('<II', itcm)
    if sp != 0x20008000 or not reset & 1 or reset >= len(itcm) or not sdram:
        raise SystemExit('unexpected images (sp %#x, reset %#x, sdram %d bytes)' % (sp, reset, len(sdram)))
    return itcm, sdram


def app_section(itcm, sdram, length):
    at = APP_FLASH + HEADER
    sec = b'\xff' * 8 + b'V111' + bytes(4) + struct.pack('<6I', at, len(itcm), 0, at + len(itcm), len(sdram), SDRAM)
    sec += itcm + sdram
    if len(sec) > length:
        raise SystemExit('the application does not fit in section b (%d > %d bytes)' % (len(sec), length))
    return sec.ljust(length, b'\xff')


def main(base_path, elf, out_path):
    with open(base_path, 'rb') as f:
        base = htfw.Firmware(f.read())
    itcm, sdram = elf_images(elf)
    old = base.data('b')
    out = base.build({'b': app_section(itcm, sdram, len(old))})
    check = htfw.Firmware(out)
    bad = [tag for tag, ok in check.verify() if not ok]
    changed = [s.tag for s in check.sections if check.data(s.tag) != base.data(s.tag)]
    if bad or changed != ['b'] or len(check.data('b')) != len(old):
        raise SystemExit('packing failed: bad CRC %s, changed %s' % (bad, changed))
    with open(out_path, 'wb') as f:
        f.write(out)
    print('%s: ITCM %d bytes, SDRAM %d bytes; section b %d bytes as in the base, the others unchanged' % (
        out_path, len(itcm), len(sdram), len(old)))


if __name__ == '__main__':
    main(*sys.argv[1:4])
