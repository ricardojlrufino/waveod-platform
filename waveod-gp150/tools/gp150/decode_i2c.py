"""Decode the codec I2C bus (bit-banged on GPIO3.4 = SCL, GPIO3.5 = SDA) from a tools/gp150/trace_boot.py trace.

    .local/venv/bin/python tools/gp150/decode_i2c.py TRACE.pkl

Prints "address:bytes" per transaction.
"""
import pickle
import sys

GPIO3, SCL, SDA = 0x401c0000, 4, 5


def decode(writes):
    dr = gdir = 0
    prev = bits = None
    out = []
    for addr, _size, value, _pc in writes:
        off = addr - GPIO3
        if off == 0:
            dr = value
        elif off == 4:
            gdir = value
        elif off == 0x84:
            dr |= value
        elif off == 0x88:
            dr &= ~value
        elif off == 0x8c:
            dr ^= value
        else:
            continue
        c = (dr >> SCL & 1) if gdir >> SCL & 1 else 1        # a released pin is pulled up
        d = (dr >> SDA & 1) if gdir >> SDA & 1 else 1
        if prev:
            pc, pd = prev
            if pc and c and pd and not d:                    # START
                bits = []
                out.append([])
            elif pc and c and not pd and d:                  # STOP
                bits = None
            elif not pc and c and bits is not None:
                bits.append(d)
                if len(bits) == 9:                           # 8 data + ACK
                    out[-1].append(int(''.join(map(str, bits[:8])), 2))
                    bits = []
        prev = (c, d)
    return [t for t in out if t]


if __name__ == '__main__':
    with open(sys.argv[1], 'rb') as f:
        for t in decode(pickle.load(f)):
            print('%02x:%s' % (t[0] >> 1, ' '.join('%02x' % b for b in t[1:])))
