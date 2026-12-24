"""Back up the presets of a GP-150 running the manufacturer's firmware, one .prst file per preset, over its USB MIDI port.

    python3 tools/gp150/backup_presets.py DIR              # every preset into DIR (a new directory)
    python3 tools/gp150/backup_presets.py DIR --from 1 --to 12

Files are named "NNN-name.prst" (NNN = the preset number, from 001), with the 1128 bytes exactly as the pedal sent them,
which presets.py reads. Nothing is written to the pedal, but reading a preset selects it: edits not yet saved on the
pedal are lost, and the preset that was active is selected again at the end.

Linux only (ALSA raw MIDI, /dev/snd/midiC*), standard library only. The protocol is ported from OpenGP150
(src/protocol.rs, src/link.rs; GPL-3.0-only).
"""
import argparse
import glob
import os
import select
import struct
import sys
import time

USB_ID = '84ef:0186'
SIZE, MAGIC = 1128, 0x04643011
PRESETS = 200
SESSION_OPEN, PRESET_READ = 0x11070, 0x33011


def crc8(data):
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = ((crc << 1) ^ 0x31 if crc & 0x80 else crc << 1) & 0xFF
    return crc


# --- SysEx framing ----------------------------------------------------------------------------------------------------------------

def to_sysex(frame):
    """8 header bytes (7 bit each) as they are, the rest as two nibbles a byte"""
    out = bytearray((0xF0, frame[0], 0)) + frame[2:8]
    for b in frame[8:]:
        out += bytes((b >> 4, b & 15))
    out[2] = crc8(out[3:]) & 0x7F
    out.append(0xF7)
    return bytes(out)


def control(kind, arg=0, tag=0):
    """a frame without a message: kind 0 = ACK, 1 = SYN, 2 = SYN-ACK"""
    frame = bytearray((0x7F, 0, 0, 0, kind, arg, tag & 0x7F, 0))
    frame[1] = crc8(frame[2:]) & 0x7F
    return to_sysex(frame)


def from_sysex(s):
    """(is control, frame)"""
    if len(s) < 10 or s[2] != crc8(s[3:-1]) & 0x7F:
        raise ValueError('bad SysEx (%d bytes)' % len(s))
    if s[3] == 0 and s[4] == 0:
        return True, s[1:-1]
    nibbles = s[9:-1]
    return False, s[1:9] + bytes((nibbles[i] << 4 | nibbles[i + 1]) & 0xFF for i in range(0, len(nibbles) - 1, 2))


def command_sysex(sub, cmd, payload, tag):
    """a command that fits one frame (every command used here does)"""
    msg = bytearray((1, 0)) + struct.pack('<H', len(payload) + 4)
    msg += bytes((sub, cmd >> 16 & 0xFF, cmd & 0xFF, cmd >> 8 & 0xFF)) + payload
    msg[1] = crc8(msg[4:])
    frame = bytearray((0x7F, 0, len(msg) & 0x7F, len(msg) >> 7, 0, 0, tag, 0)) + msg
    frame[1] = crc8(frame[2:]) & 0x7F
    return to_sysex(frame)


def lzo1x_decompress(src):
    out = bytearray()
    ip = 0

    def byte():
        nonlocal ip
        ip += 1
        return src[ip - 1]

    def extended(base):
        b = byte()
        while b == 0:
            base += 255
            b = byte()
        return base + b

    def literals(n):
        nonlocal ip
        if ip + n > len(src):
            raise ValueError('truncated LZO stream')
        out.extend(src[ip:ip + n])
        ip += n

    # state: how many literals the previous instruction copied (0, 1..3, or 4 for "a long run")
    state = 0
    if src[0] > 17:
        n = byte() - 17
        literals(n)
        state = min(n, 4)
    while True:
        t = byte()
        if t >= 64:
            length, distance, trail = (t >> 5) + 1, 1 + (t >> 2 & 7) + (byte() << 3), t & 3
        elif t >= 32:
            length = (t & 31 or extended(31)) + 2
            lo, hi = byte(), byte()
            distance, trail = 1 + (lo >> 2) + (hi << 6), lo & 3
        elif t >= 16:
            length = (t & 7 or extended(7)) + 2
            lo, hi = byte(), byte()
            distance, trail = ((t & 8) << 11) + (lo >> 2) + (hi << 6), lo & 3
            if distance == 0:
                return bytes(out)                       # end of stream
            distance += 0x4000
        elif state == 0:                                # a literal run
            literals((t or extended(15)) + 3)
            state = 4
            continue
        else:
            length = 3 if state == 4 else 2
            distance = 1 + (t >> 2) + (byte() << 2) + (0x800 if state == 4 else 0)
            trail = t & 3
        if distance > len(out):
            raise ValueError('bad LZO match distance')
        for _ in range(length):
            out.append(out[-distance])
        literals(trail)
        state = trail


def decode(msg):
    """(cmd, body) of a reassembled message"""
    flags, crc, length = msg[0], msg[1], struct.unpack_from('<H', msg, 2)[0]
    inner = bytes(msg[4:])
    if flags & 1 and crc8(inner) != crc:
        raise ValueError('bad message CRC')
    if flags & 2:
        inner = lzo1x_decompress(inner)
        if len(inner) != length:
            raise ValueError('decompressed %d bytes, expected %d' % (len(inner), length))
    return inner[1] << 16 | inner[3] << 8 | inner[2], inner[4:]


# --- the pedal --------------------------------------------------------------------------------------------------------------------

def find_device():
    for usbid in glob.glob('/proc/asound/card*/usbid'):
        with open(usbid) as f:
            if f.read().strip() == USB_ID:
                card = os.path.basename(os.path.dirname(usbid))[4:]
                devices = sorted(glob.glob('/dev/snd/midiC%sD*' % card))
                if devices:
                    return devices[0]
    raise SystemExit('no GP-150 found (USB %s). Is it connected to this computer and on?' % USB_ID)


class Pedal:
    def __init__(self, fd):
        self.fd, self.pending, self.tag, self.parts = fd, bytearray(), 0, {}

    def write(self, data):
        while data:
            select.select([], [self.fd], [], 1)
            data = data[os.write(self.fd, data):]

    def read_sysex(self, deadline):
        """the next F0 .. F7, or None at the deadline"""
        while True:
            end = self.pending.find(0xF7)
            if end >= 0:
                chunk, self.pending = self.pending[:end + 1], self.pending[end + 1:]
                start = chunk.rfind(0xF0)
                if start >= 0:
                    return bytes(chunk[start:])
                continue
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([self.fd], [], [], left)[0]:
                return None
            data = os.read(self.fd, 4096)
            if not data:
                raise SystemExit('the MIDI port closed (pedal disconnected?)')
            self.pending += bytes(b for b in data if b < 0xF8)          # drop real-time bytes

    def receive(self, deadline):
        """('ctl', kind, arg, tag) or ('msg', cmd, body), or None at the deadline; acknowledges every message"""
        while True:
            s = self.read_sysex(deadline)
            if s is None:
                return None
            try:
                is_control, f = from_sysex(s)
                if is_control:
                    if f[4] == 1:
                        self.write(control(2, 2))
                    return 'ctl', f[4], f[5], f[6]
                total, offset, tag = f[2] | f[3] << 7, f[4] | f[5] << 7, f[6]
                buf, got = self.parts.setdefault(tag, (bytearray(total), set()))
                data = f[8:]
                if len(buf) != total or offset + len(data) > total:
                    del self.parts[tag]
                    continue
                buf[offset:offset + len(data)] = data
                got.update(range(offset, offset + len(data)))
                if len(got) < total:
                    continue
                del self.parts[tag]
                cmd, body = decode(buf)
                self.write(control(0, 0, tag))
                return 'msg', cmd, body
            except (ValueError, IndexError) as e:
                print('  ignored: %s' % e, file=sys.stderr)

    def open_session(self):
        for _ in range(2):
            self.write(control(1, 2))
            event = self.receive(time.monotonic() + 0.3)
            if event and event[0] == 'ctl' and event[1] in (1, 2):
                break
        try:
            self.command(3, SESSION_OPEN, b'')
        except TimeoutError:
            pass                                        # as OpenGP150: not every firmware answers it

    def command(self, sub, cmd, payload, timeout=2.0):
        """send and return the body of the reply"""
        self.tag = self.tag % 127 + 1
        packet = command_sysex(sub, cmd, payload, self.tag)
        self.parts.clear()
        self.write(packet)
        deadline = time.monotonic() + timeout
        acked, retries = False, 2
        while time.monotonic() < deadline:
            event = self.receive(min(deadline, time.monotonic() + 1.2))
            if event is None:
                if not acked and retries:
                    retries -= 1
                    self.write(packet)
            elif event[0] == 'msg':
                if event[1] == cmd:
                    return event[2]
            elif event[1] == 0 and event[3] == self.tag:
                if event[2]:
                    raise ValueError('the pedal refused command %#x' % cmd)
                acked = True
        raise TimeoutError('no reply to command %#x' % cmd)

    def read_preset(self, slot=None):
        """(slot from 0, name, the .prst bytes); without a slot, the active preset"""
        arg = b'\xff\xff\x01' if slot is None else struct.pack('<HB', slot, 0)
        d = self.command(3, PRESET_READ, b'\x11\x30\x02\x00' + arg)
        if len(d) != SIZE or struct.unpack_from('<I', d)[0] != MAGIC:
            raise ValueError('the reply is not a preset (%d bytes)' % len(d))
        return struct.unpack_from('<H', d, 4)[0], d[0x2c:0x3c].split(b'\0')[0].decode('ascii', 'replace'), d


def backup(pedal, directory, first, last):
    """presets first .. last (from 1); returns (how many were saved, the failures)"""
    current = pedal.read_preset()                   # asked by number, the active preset is not sent: keep this copy
    active = selected = current[0]
    print('active preset: %03d' % (active + 1))
    saved, failed, silent = 0, [], 0
    try:
        for n in range(first, last + 1):
            try:
                if n - 1 == selected:                       # only the first one asked can be the selected preset
                    slot, name, data = current if selected == active else pedal.read_preset()
                else:
                    selected = n - 1
                    slot, name, data = pedal.read_preset(n - 1)
                silent = 0
                if slot != n - 1:
                    raise ValueError('the pedal answered with preset %03d' % (slot + 1))
                safe = ''.join(c if c.isprintable() and c not in '/\\:' else '_' for c in name).strip()
                with open(os.path.join(directory, '%03d-%s.prst' % (n, safe)), 'xb') as f:
                    f.write(data)
                print('%03d %s' % (n, name))
                saved += 1
            except (TimeoutError, ValueError) as e:
                failed.append('%03d: %s' % (n, e))
                silent += isinstance(e, TimeoutError)
                if silent == 3:
                    failed.append('stopped: the pedal no longer answers')
                    break
            time.sleep(0.08)
    finally:
        try:
            if selected != active:
                pedal.read_preset(active)
        except (TimeoutError, ValueError, OSError) as e:
            print('could not select preset %03d again: %s' % (active + 1, e), file=sys.stderr)
    return saved, failed


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('directory', help='where to write the files; must not exist')
    ap.add_argument('--from', dest='first', type=int, default=1, help='first preset (default 1)')
    ap.add_argument('--to', dest='last', type=int, default=PRESETS, help='last preset (default %d)' % PRESETS)
    ap.add_argument('--device', help='raw MIDI device (default: the GP-150 found in /proc/asound)')
    args = ap.parse_args()
    if not 1 <= args.first <= args.last:
        ap.error('--from must be between 1 and --to')
    device = args.device or find_device()
    try:
        fd = os.open(device, os.O_RDWR | os.O_NONBLOCK)
    except OSError as e:
        raise SystemExit('%s: %s (another program using the MIDI port?)' % (device, e.strerror))
    try:
        os.mkdir(args.directory)
        pedal = Pedal(fd)
        pedal.open_session()
        saved, failed = backup(pedal, args.directory, args.first, args.last)
    except (TimeoutError, ValueError) as e:
        raise SystemExit(str(e))
    finally:
        os.close(fd)
    print('%d presets saved in %s' % (saved, args.directory))
    if failed:
        raise SystemExit('failed:\n  ' + '\n  '.join(failed))


if __name__ == '__main__':
    main()
