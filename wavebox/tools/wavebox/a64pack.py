#!/usr/bin/env python3
"""The GP-150's own effect modules as vfx-arm64 effects (.vfx files the wavebox installs, see docs/wavebox/vfx.md).

    python3 a64pack.py FIRMWARE.bin OUTDIR [NAME ...]         one OUTDIR/<menu>-<name>.vfx per module

Each module is translated by a64xlate.py (Thumb-2 + VFP -> AArch64, its own arena, no change to what it computes), assembled
in the wavebox container, and wrapped in the record of the target (the format of the SDK's targets/vfx-arm64/pack.py:
"VA64", the metadata, no relocations, the image) and in a container. Only the nine blocks the box lists are made (the menus
PRE WAH DST AMP NR EQ MOD DLY RVB); NS, CAB and VOL are engines of the pedal's own that the box replaces.
Needs: capstone (a venv), docker with the wavebox image (the assembler), the SDK of the effects beside the repository
(tonefx-vfx-effects-sdk) for its container writer.
"""
import base64
import json
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.environ.get('GP150_DIR') or os.path.join(HERE, '..', '..', '..', 'waveod-gp150'), 'tools', 'gp150'))
sys.path.insert(0, HERE)
SDK = os.environ.get('VFX_SDK') or os.path.join(HERE, '..', '..', '..', '..', '..', 'tonefx-vfx-effects-sdk')
sys.path.insert(0, os.path.join(SDK, 'src', 'spec', 'tools'))

import a64xlate
try:
    import vfxfile                     # the SDK's container writer: only a64pack's own .vfx files need it (a64convert.py does without)
except ImportError:
    vfxfile = None

MAGIC, VERSION = b'VA64', 1
HEAD = struct.Struct('<4s12I')
KNOB = struct.Struct('<4f H 4B 2H H')
BLOCK_OF_MENU = {0: 'pre', 1: 'wah', 2: 'drive', 4: 'amp', 5: 'gate', 7: 'eq', 8: 'mod', 9: 'delay', 10: 'reverb'}
BLOCKS = ('gate', 'pre', 'wah', 'drive', 'amp', 'eq', 'mod', 'delay', 'reverb')
NAME_LEN, CATEGORY_LEN, PARAM_LEN = 23, 11, 11
IMAGE = 'wavebox'
LOW = 0x3e000                          # the lowest address any module uses is 0x3e200 (the PRE window): the image stays below it


def assemble(work, tag):
    """tag.s -> tag.bin (the flat .text), in the container that has the aarch64 binutils"""
    cmd = 'aarch64-linux-gnu-as -o %s.o %s.s && aarch64-linux-gnu-objcopy -O binary -j .text %s.o %s.bin' % ((tag,) * 4)
    r = subprocess.run(['docker', 'run', '--rm', '-u', '%d:%d' % (os.getuid(), os.getgid()), '-v', work + ':/w', '-w', '/w',
                        IMAGE, 'sh', '-ec', cmd], capture_output=True, text=True)
    if r.returncode:
        raise RuntimeError('assembler: ' + r.stderr.strip()[:300])
    with open(os.path.join(work, tag + '.bin'), 'rb') as f:
        return f.read()


def metadata(e, block):
    strings, seen = bytearray(), {}

    def s(t):
        if t not in seen:
            seen[t] = len(strings)
            strings.extend(t.encode('latin1') + b'\0')
        return seen[t]
    name = e.name[:NAME_LEN]
    cat = (e.category or 'Effect')[:CATEGORY_LEN]
    out = bytearray(struct.pack('<IBBHHH', int(e.id), len(e.params), BLOCKS.index(block), 0, s(name), s(cat)))
    for p in e.params:
        unit = 1 if (p.min, p.max) == (0.0, 100.0) else 0              # percent: what the panel shows for 0..100
        out += KNOB.pack(p.min, p.max, p.step, p.default, s(p.name[:PARAM_LEN]), p.idx, unit, 0, 0xff, 0xffff, 0xffff, 0)
    out += strings
    return bytes(out) + b'\0' * (-len(out) % 4)


def record(e, block, image, cost=None):
    meta = metadata(e, block)
    meta_at = HEAD.size
    rel_at = meta_at + len(meta)
    image_at = (rel_at + 15) & ~15
    total = image_at + len(image)
    total += -total % 4
    if len(image) > LOW:
        raise ValueError('the image (%d bytes) reaches the addresses the module uses' % len(image))
    memsz = a64xlate.ARENA
    cost = max(1, min(100, int(e.cost if cost is None else cost)))
    # Init is the image's first word (a branch), Process the second; flags 1: the module may read the chain's input (aux)
    head = HEAD.pack(MAGIC, VERSION, total, image_at, len(image), memsz, 0, 4, 0, rel_at, meta_at, cost, 3)
    out = head + meta + bytes(image_at - rel_at) + image
    return out + bytes(total - len(out))


def vfx_file(e, block, rec):
    """the .vfx JSON of one module for the target vfx-arm64"""
    box = vfxfile.pack_container('vfx-arm64', 1, block, int(e.id), e.name[:NAME_LEN], rec)
    manifest = dict(name=e.name[:NAME_LEN], category=(e.category or 'Effect')[:CATEGORY_LEN], block=block, id='0x%08x' % int(e.id),
                    description='GP-150 effect module %s translated to AArch64 (a64xlate.py).' % e.name)
    return box, manifest


def build(P, e, mi, work, tag):
    w = P.windows[mi]
    asm, x = a64xlate.render(e.name, e.code, w.code, e.init, e.process, e.const, w.sram, work, tag)
    with open(os.path.join(work, tag + '.s'), 'w') as f:
        f.write(asm)
    return assemble(work, tag)


def main():
    from core.project import GP150
    fw, out = sys.argv[1], os.path.abspath(sys.argv[2])
    want = sys.argv[3:]
    os.makedirs(out, exist_ok=True)
    P = GP150.open(fw)
    n = 0
    for mi, pos, e in P.library.entries():
        if mi not in BLOCK_OF_MENU or e.name == 'None' or (want and e.name not in want):
            continue
        block = BLOCK_OF_MENU[mi]
        tag = '%02d_%02d' % (mi, pos)
        try:
            image = build(P, e, mi, out, tag)
            rec = record(e, block, image)
            box, manifest = vfx_file(e, block, rec)
        except (a64xlate.Unsupported, RuntimeError, ValueError, getattr(vfxfile, "BadFile", ValueError)) as ex:
            print('%-16s skipped: %s' % (e.name, ex))
            continue
        path = os.path.join(out, '%s.vfx' % tag)
        doc = dict(manifest, builds=[dict(target='vfx-arm64', abi=1, binary=dict(encoding='base64', data=base64.b64encode(box).decode()))])
        with open(path, 'w') as f:
            json.dump(doc, f, indent=1)
        with open(os.path.join(out, tag + '.va64'), 'wb') as f:
            f.write(rec)
        for ext in ('.s', '.o', '.bin', '.code', '.const'):
            try:
                os.remove(os.path.join(out, tag + ext))
            except OSError:
                pass
        n += 1
        print('%-16s %-8s %6d bytes' % (e.name, block, len(box)))
    print('%d effects in %s' % (n, out))


if __name__ == '__main__':
    main()
