#!/usr/bin/env python3
"""The factory cabinets of the firmware as WAVs (48 kHz, 24 bits) and cabs.tsv, for wavebox's <--ir>/factory/.

    python3 export_cabs.py FIRMWARE.bin OUTDIR        (OUTDIR must not exist)
"""
import os, struct, sys, wave
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from core import cab, htfw, library
fw = htfw.Firmware(open(sys.argv[1], 'rb').read())
out = sys.argv[2]; os.makedirs(out)
bank = fw.data('e')
lines = ['# numero\tid\tnome\tcategoria\tarquivo']
for k, (name, cat, raw) in enumerate(cab.factory(fw)):
    eid = struct.unpack_from('<I', bank, cab.TABLE + cab.REC * k + 4)[0]
    v = struct.unpack('<%di' % cab.SAMPLES, raw)
    assert all(-(1 << 23) <= x < (1 << 23) for x in v), name
    fn = '%02d-%s.wav' % (k + 1, name.replace('/', '_'))
    with wave.open(os.path.join(out, fn), 'wb') as w:
        w.setnchannels(1); w.setsampwidth(3); w.setframerate(cab.RATE)
        w.writeframes(b''.join(struct.pack('<i', x)[:3] for x in v))
    lines.append('%d\t0x%08x\t%s\t%s\t%s' % (k + 1, eid, name, cat, fn))
open(os.path.join(out, 'cabs.tsv'), 'w').write('\n'.join(lines) + '\n')
print(len(lines) - 1, 'IRs'); print('\n'.join(l for l in lines if 'UK 30' in l))
for e in library.Library(fw.data('d')).menus[6]:
    print(e.name, hex(e.id), [(p.name, p.idx, p.min, p.max, p.step, p.default) for p in e.params])
