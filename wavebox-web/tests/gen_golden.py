"""Reference vectors for the TypeScript port of the SysEx framing and LZO, made with the Python of waveod Studio
(studio/waveod_studio/usb/htmidi.py). Run from wavebox-web: npm run golden"""
import json, os, random, sys
sys.path.insert(0, os.path.join(os.environ.get('WAVEOD_DIR') or os.path.join(os.path.dirname(__file__), '..', '..', 'waveod'), 'studio'))
from waveod_studio.usb import htmidi as h

rng = random.Random(7)
def blob(n, runs=False):
    if runs:
        return bytes((i // 7 * 13) & 255 for i in range(n))
    return bytes(rng.randrange(256) for _ in range(n))

# streams from a real LZO1X compressor are not available here: the decoder is checked on stored ones (every length
# class) and on hand-made streams with matches (below), the encoder against Python byte for byte
stored = []
for n in (0, 1, 17, 238, 239, 255, 256, 273, 274, 528, 6000):
    data = blob(n)
    stored.append({'n': n, 'data': data.hex(), 'z': h.lzo1x_store(data).hex()})
for s in stored:
    assert h.lzo1x_decompress(bytes.fromhex(s['z'])) == bytes.fromhex(s['data'])

# streams with matches, built by hand: the literals "abcd", a match of length L from distance d (d <= 4, so L > d overlaps and
# repeats), the end marker. M2 (code >= 64, one operand byte) and M3 (code 32..63, two operand bytes). The expected output is
# worked out here, not by the decoder; the Python decoder must agree
matches = []
lit = bytes([4 + 17]) + b'abcd'
for L in range(3, 9):
    for d in range(1, 5):
        for kind in ('M2', 'M3'):
            if kind == 'M2':
                code = bytes([((L - 1) << 5) | ((d - 1) << 2), 0])
            elif L - 2 < 32:
                code = bytes([32 | (L - 2), (d - 1) << 2, 0])
            out = bytearray(b'abcd')
            for i in range(L):
                out.append(out[-d])
            z = lit + code + bytes([0x11, 0, 0])
            assert h.lzo1x_decompress(z) == bytes(out), (kind, L, d)
            matches.append({'z': z.hex(), 'out': bytes(out).hex(), 'what': '%s L=%d d=%d' % (kind, L, d)})

packs = []
for cmd, n in ((0x1F000001, 0), (0x1F000002, 5), (0x1F000004, 300), (0x1F000003, 1500), (0x10000000, 8000)):
    payload = blob(n)
    msg = h.message(cmd, payload)
    pk = h.packets(msg, h.FLAG_DATA)
    rx = h.Reassembler()
    got = None
    for p in pk:
        got = rx.feed(p) or got
    assert got and got[1] == cmd and got[2] == payload
    packs.append({'cmd': cmd, 'payload': payload.hex(), 'message': msg.hex(), 'packets': [p.hex() for p in pk]})

json.dump({'stored': stored, 'matches': matches, 'packs': packs}, sys.stdout)
