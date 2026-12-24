"""The computer's end of the pedal's USB in the emulator: the device controller's registers (ChipIdea, as
waveod's usb_dcd.c drives it) and a host that enumerates the pedal and then runs core.flash's own update protocol
over the MIDI port. Used by emu_waveod.py."""
import collections
import struct

from core import flash

USB1, PLL_USB1 = 0x402e0000, 0x400d8010
USBCMD, USBSTS, QHLIST, PORTSC, SETUPSTAT, PRIME, FLUSH, STAT, COMPLETE = (
    USB1 + x for x in (0x140, 0x144, 0x158, 0x184, 0x1ac, 0x1b0, 0x1b4, 0x1b8, 0x1bc))
UI, PCI, URI = 1, 4, 1 << 6
CIN_LEN = (0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1)


class Controller:
    """the registers: Pedal._mmio hands them over"""

    def __init__(self):
        self.sts, self.complete, self.setup_stat, self.primed = 0, 0, 0, {}
        self.speed = 2                                      # PORTSC speed: 2 high, 0 full (a host without high speed)

    def write(self, uc, reg, value, regs):
        if reg == USBSTS:
            self.sts &= ~value
        elif reg == COMPLETE:
            self.complete &= ~value
        elif reg == SETUPSTAT:
            self.setup_stat &= ~value
        elif reg == USBCMD and value & 2:                   # controller reset: done at once
            self.__init__()
            regs[reg] = value & ~2
        elif reg == FLUSH:
            for bit in [b for b in self.primed if value & 1 << b]:
                del self.primed[bit]
        elif reg == PRIME:
            for bit in range(32):
                if value & 1 << bit:
                    index = 2 * (bit & 15) + (bit >> 4)
                    head = regs.get(QHLIST, 0) + 64 * index
                    self.primed[bit] = struct.unpack('<I', bytes(uc.mem_read(head + 8, 4)))[0]

    def read(self, reg, value):
        if reg == USBSTS:
            return self.sts
        if reg == COMPLETE:
            return self.complete
        if reg == SETUPSTAT:
            return self.setup_stat
        if reg in (PRIME, FLUSH):
            return 0
        if reg == STAT:
            return sum(1 << b for b in self.primed)
        if reg == PORTSC:
            return self.speed << 26
        if reg == PLL_USB1:
            return value | 0x80000000                       # locked
        return value


class Host:
    def __init__(self, pedal, sym):
        self.p, self.sym, self.c = pedal, sym, pedal.usb
        self.rx = bytearray()                              # MIDI bytes from the pedal

    def irq(self, sts):
        self.c.sts |= sts
        self.p.call(self.sym['usb_otg1_irq'])

    def _take(self, bit, data=None):
        """complete the transfer queued on a primed endpoint: IN returns its bytes, OUT receives `data`"""
        uc, at = self.p.uc, self.c.primed[bit]
        nxt, token, buf = struct.unpack('<3I', bytes(uc.mem_read(at, 12)))
        size = token >> 16 & 0x7fff
        if data is None:
            out, left = bytes(uc.mem_read(buf, size)) if size else b'', 0
        else:
            if len(data) > size:
                raise SystemExit('USB OUT of %d bytes into %d' % (len(data), size))
            if data:
                uc.mem_write(buf, data)
            out, left = data, size - len(data)
        uc.mem_write(at + 4, struct.pack('<I', left << 16 | token & 0x8000))
        if nxt & 1:
            del self.c.primed[bit]
        else:
            self.c.primed[bit] = nxt
        self.c.complete |= 1 << bit
        self.irq(UI)
        return out

    def reset(self):
        self.irq(URI)
        self.irq(PCI)                                       # the controller reports the speed it came up in

    def control(self, kind, request, value, index=0, length=0):
        """one control transfer; the data of an IN one, None on a stall"""
        head = self.p.regs[QHLIST]
        self.p.uc.mem_write(head + 0x28, struct.pack('<BBHHH', kind, request, value, index, length))
        self.c.setup_stat |= 1
        self.irq(UI)
        if self.p.regs.get(USB1 + 0x1c0, 0) & 1 << 16:
            self.p.regs[USB1 + 0x1c0] = 0                   # the stall ends with the next SETUP
            return None
        data = bytearray()
        while 16 in self.c.primed:
            data += self._take(16)
        if 0 in self.c.primed:                              # status stage of an IN transfer
            self._take(0, b'')
        return bytes(data)

    def enumerate(self):
        self.reset()
        device = self.control(0x80, 6, 0x100, length=18)
        self.control(0x00, 5, 5)
        config = self.control(0x80, 6, 0x200, length=9)
        config = self.control(0x80, 6, 0x200, length=struct.unpack_from('<H', config, 2)[0])
        product = self.control(0x80, 6, 0x300 | device[15], 0x409, 255)[2:].decode('utf-16le')
        self.control(0x00, 9, 1)
        return device, config, product

    def clock_rate(self):
        """the audio clock source's GET_CUR sampling frequency (UAC 2.0, entity 0x11 on interface 0), None on a stall"""
        data = self.control(0xa1, 1, 0x0100, 0x1100, 4)
        return struct.unpack('<I', data)[0] if data and len(data) == 4 else None

    def set_interface(self, iface, alt):
        return self.control(0x01, 11, alt, iface) is not None

    def stream(self, ms, play=None):
        """`record` while the computer also plays: `play(n)` returns frame n's six playback samples (int32 each, 24 bits in
        4 bytes), sent on the playback endpoint (0x01, bit 1) as the 6 frames of a microframe, 8 microframes a millisecond"""
        packets, n = [], 0
        for _ in range(ms):
            self.p.run(1, self.sym)
            self.p.audio_block(self.sym)
            for _ in range(8):
                if play and 1 in self.c.primed:
                    self._take(1, b''.join(struct.pack('<6i', *play(n + i)) for i in range(6)))
                    n += 6
                if 17 in self.c.primed:
                    packets.append(self._take(17))
        return packets

    def record(self, ms):
        """the isochronous packets the pedal sends on the recording endpoint (0x81, bit 17) during `ms` milliseconds,
        one audio block a millisecond (called here: the emulated NVIC_ISER keeps only the last write, so the audio
        interrupt's bit, set by audio_start, is often gone)"""
        packets = []
        for _ in range(ms):
            self.p.run(1, self.sym)
            self.p.audio_block(self.sym)
            for _ in range(8):                              # a completed transfer is queued again at once
                if 17 not in self.c.primed:
                    break
                packets.append(self._take(17))
        return packets

    def send(self, message):
        """one SysEx to the pedal as USB MIDI event packets, then time for its main loop"""
        packets = bytearray()
        while len(message) > 3:
            packets += bytes((4,)) + message[:3]
            message = message[3:]
        packets += bytes((4 + len(message),)) + message.ljust(3, b'\0')
        for i in range(0, len(packets), 512):
            self.p.run(1, self.sym)
            self._take(3, bytes(packets[i:i + 512]))
        self.p.run(30, self.sym)

    def channel(self, status, a, b=0):
        """one control or program change as its USB MIDI event packet, then time for the main loop"""
        self.p.run(1, self.sym)
        self._take(3, bytes((status >> 4, status, a, b)))
        self.p.run(60, self.sym)

    def receive(self):
        while not self.p.reset and 19 in self.c.primed:     # endpoint 0x83
            data = self._take(19)
            for i in range(0, len(data), 4):
                self.rx += data[i + 1:i + 1 + CIN_LEN[data[i] & 15]]


class Link(flash.Link):
    """core.flash's link over the emulated USB instead of a raw MIDI device"""

    def __init__(self, host):
        self.host, self.log, self.trace, self.t0 = host, lambda *a: None, None, 0.0
        self.rx, self.pending, self.partial = bytearray(), [], None
        self.seq, self.seen, self.retries = 0, collections.deque(maxlen=8), 0

    def write(self, frs):
        for f in frs:
            self.host.send(f)

    def _read_frames(self, timeout):
        self.host.receive()
        out = []
        data = self.host.rx
        while 0xf7 in data:
            end = data.index(0xf7) + 1
            p = flash.parse_frame(bytes(data[:end]))
            del data[:end]
            if p:
                out.append(p)
        return out

    def wait(self, kind, match, timeout):
        """the pedal has had its time when send() returned: no real waiting"""
        for _ in range(3):
            self._pump(0)
            for i, (k, seq, payload) in enumerate(self.pending):
                if k == kind and match(seq, payload):
                    del self.pending[i]
                    return seq, payload
        return None
