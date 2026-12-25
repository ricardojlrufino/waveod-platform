#!/usr/bin/env python3
"""Install-time conversion of a GP-150 effect (the build for the target gp150 of a .vfx file) into a vfx-arm64 record (.va64).

    python3 a64convert.py FILE.vfx OUTDIR            writes OUTDIR/<id>.va64 (and prints the block, the id and the name)
    python3 a64convert.py FILE.vfx OUTDIR --vfx      also OUTDIR/<id>.vfx: the container for the target vfx-arm64
    python3 a64convert.py FILE.bin OUTDIR --container   FILE.bin is the gp150 container itself (what the panel sends, put
        together); writes OUTDIR/<id>.vfx64: the container of the target vfx-arm64, which wavebox keeps in its slots' place

It is what a64pack.py does for the modules of the firmware, with the module taken from the container instead (the record of the
target gp150 is a library entry, tools/gp150/core/library.py) and the window of its block from the table below (the firmware's
own, read by core/app.py find_windows). Runs on the box: python3, capstone (python3-capstone) and the aarch64 `as` / `objcopy`
(binutils); on the PC without them the docker image wavebox is used. The translation is a64xlate.py's, bit-exact with the
emulator (a64check.py); a module it cannot translate is refused (a64xlate.Unsupported) and nothing is written.
"""
import base64
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(os.environ.get('GP150_DIR') or os.path.join(HERE, '..', '..', '..', 'waveod-gp150'), 'tools', 'gp150'))      # in the repository; on the box core/ is beside this file

import a64pack
import a64xlate
from core.library import Entry

HEADER = struct.Struct('<4sHHII16sHBBI24s')
MENU_OF_BLOCK = {'gate': 5, 'pre': 0, 'wah': 1, 'drive': 2, 'amp': 4, 'eq': 7, 'mod': 8, 'delay': 9, 'reverb': 10}
# menu: (start of the code window, the module's SRAM window) of the GP-150 V1.1.1 firmware
WINDOWS = {0: (0x3e200, 0x81600000), 1: (0x42200, 0x81656400), 2: (0x44200, 0x81656400), 4: (0x61600, 0x8166cc00),
           5: (0x66a00, 0x8166f400), 7: (0x6b600, 0x8168f400), 8: (0x6de00, 0x8168f400), 9: (0x71e00, 0x816ee400),
           10: (0x74e00, 0x81af8000)}


class Refused(Exception):
    pass


def container(doc_or_path):
    """-> (block, id, record) of the build for the target gp150"""
    with open(doc_or_path, 'rb') as f:
        data = f.read()
    if data[:4] == b'VFX\0':
        raw = data
    else:
        try:
            doc = json.loads(data.decode('utf-8'))
        except ValueError:
            raise Refused('neither a VFX container nor a .vfx file')
        for b in doc.get('builds', []):
            if b.get('target') == 'gp150':
                raw = base64.b64decode(b['binary']['data'])
                break
        else:
            raise Refused('no build for the target gp150')
    if len(raw) < HEADER.size:
        raise Refused('the container is shorter than its header')
    magic, version, header, total, crc, target, abi, block, flags, eid, name = HEADER.unpack_from(raw)
    if magic != b'VFX\0' or total != len(raw) or header < HEADER.size or block >= len(a64pack.BLOCKS):
        raise Refused('not a VFX container')
    if zlib.crc32(raw[:12] + bytes(4) + raw[16:]) != crc:
        raise Refused('the CRC of the container does not match')
    if target.rstrip(b'\0') != b'gp150':
        raise Refused('the container is not for gp150')
    return a64pack.BLOCKS[block], eid, raw[header:]


def pack_container(block, eid, name, record):
    """the container of the target vfx-arm64 (vfxfile.pack_container, which needs the SDK)"""
    record = bytes(record) + bytes(-len(record) % 4)
    fields = [b'VFX\0', 5, HEADER.size, HEADER.size + len(record), 0, b'vfx-arm64', 1, a64pack.BLOCKS.index(block), 0, eid,
              name.encode('latin1')[:23]]
    fields[4] = zlib.crc32(HEADER.pack(*fields) + record)
    return HEADER.pack(*fields) + record


def assemble(work, tag):
    """tag.s -> the flat .text: the local binutils, or the docker image when there are none"""
    if shutil.which('as') and shutil.which('objcopy') and os.uname().machine == 'aarch64':
        r = subprocess.run(['sh', '-ec', 'as -o %s.o %s.s && objcopy -O binary -j .text %s.o %s.bin' % ((tag,) * 4)],
                           cwd=work, capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError('assembler: ' + r.stderr.strip()[:300])
        with open(os.path.join(work, tag + '.bin'), 'rb') as f:
            return f.read()
    return a64pack.assemble(work, tag)


def convert(path):
    """-> (block, entry, the .va64 record)"""
    block, eid, rec = container(path)
    menu = MENU_OF_BLOCK[block]
    if menu not in WINDOWS:
        raise Refused('no window for the block %s' % block)
    try:
        e = Entry(rec)
    except ValueError as ex:
        raise Refused(str(ex))
    if e.id != eid:
        raise Refused('the identifier of the container (%#x) is not the effect\'s (%#x)' % (eid, e.id))
    code_at, sram = WINDOWS[menu]
    if not e.entry_points_in(code_at):
        raise Refused('Init and Process are not in the code window of the block %s' % block)
    work = tempfile.mkdtemp(prefix='a64conv')
    try:
        asm, _ = a64xlate.render(e.name, e.code, code_at, e.init, e.process, e.const, sram, work, 'm')
        with open(os.path.join(work, 'm.s'), 'w') as f:
            f.write(asm)
        image = assemble(work, 'm')
    finally:
        shutil.rmtree(work, ignore_errors=True)
    return block, e, a64pack.record(e, block, image)


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    path, out = argv[1], os.path.abspath(argv[2])
    try:
        block, e, rec = convert(path)
    except (Refused, a64xlate.Unsupported, RuntimeError, ValueError) as ex:
        print('%s: %s' % (path, ex), file=sys.stderr)
        return 1
    os.makedirs(out, exist_ok=True)
    tag = '%08x' % e.id
    if '--container' not in argv:
        with open(os.path.join(out, tag + '.va64'), 'wb') as f:
            f.write(rec)
    if '--container' in argv:
        with open(os.path.join(out, tag + '.vfx64'), 'wb') as f:
            f.write(pack_container(block, e.id, e.name, rec))
    if '--vfx' in argv:
        box, manifest = a64pack.vfx_file(e, block, rec)
        doc = dict(manifest, builds=[dict(target='vfx-arm64', abi=1, binary=dict(encoding='base64', data=base64.b64encode(box).decode()))])
        with open(os.path.join(out, tag + '.vfx'), 'w') as f:
            json.dump(doc, f, indent=1)
    print('%s %s 0x%08x %d' % (block, e.name, e.id, len(rec)))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
