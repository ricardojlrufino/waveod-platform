"""The pedal's USB-MIDI ports on Linux (the ALSA rawmidi devices, no packages): list_ports() and Port, the same as
htmidi's winmm ones (htmidi picks this module on Linux).

Port reads and writes /dev/snd/midiC<card>D<device> directly. A thread drains the input into a buffer (the kernel's
own holds only 4 KB), which receive() cuts into complete SysEx messages.
"""
import errno
import glob
import os
import re
import select
import threading

from waveod_studio.i18n import tr

from .htmidi import PortError, _pick


def _devices():
    """[(name, path)] of the rawmidi devices; the name is the first line of the device's /proc/asound entry"""
    found = []
    for path in glob.glob('/dev/snd/midiC*D*'):
        card, device = map(int, re.search(r'midiC(\d+)D(\d+)$', path).groups())
        try:
            with open('/proc/asound/card%d/midi%d' % (card, device), encoding='utf-8', errors='replace') as f:
                name = f.readline().strip()
        except OSError:
            continue                             # unplugged between the two looks
        found.append((card, device, name, path))
    return [(name, path) for _, _, name, path in sorted(found)]


def list_ports():
    """(input names, output names): a rawmidi device is both"""
    names = [name for name, _ in _devices()]
    return names, list(names)


class Port:
    """SysEx in/out on the pedal's USB-MIDI port (ALSA rawmidi)"""

    def __init__(self, want=None):
        devices = _devices()
        self.name, path = devices[_pick([n for n, _ in devices], want)]
        try:
            self.fd = os.open(path, os.O_RDWR | os.O_NONBLOCK)
        except OSError as e:
            raise PortError(tr('py.midi_call_failed', call='open ' + path, code=e.errno)) from None
        self.lock = threading.Lock()
        self.stream = bytearray()
        self.partial = bytearray()
        self.failed = 0                          # errno once reading stops working (unplugged)
        self.stop_r, self.stop_w = os.pipe()
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self):
        while True:
            ready = select.select([self.fd, self.stop_r], [], [])[0]
            if self.stop_r in ready:
                return
            try:
                got = os.read(self.fd, 4096)
            except BlockingIOError:
                continue
            except OSError as e:
                self.failed = e.errno or errno.EIO
                return
            if not got:
                self.failed = errno.ENODEV
                return
            with self.lock:
                self.stream += bytes(b for b in got if b < 0xF8)     # real-time bytes may sit inside a SysEx

    def _check(self):
        if self.failed:
            raise PortError(tr('py.midi_call_failed', call='read', code=self.failed))

    def send(self, sysex):
        self._check()
        data = memoryview(bytes(sysex))
        while data:
            if not select.select([], [self.fd], [], 2)[1]:
                raise PortError(tr('py.midi_send_timeout'))
            try:
                data = data[os.write(self.fd, data):]
            except BlockingIOError:
                continue
            except OSError as e:
                raise PortError(tr('py.midi_call_failed', call='write', code=e.errno)) from None

    def receive(self):
        """complete SysEx messages received so far"""
        self._check()
        with self.lock:
            self.partial += self.stream
            self.stream.clear()
        out = []
        while 0xF7 in self.partial:
            e = self.partial.index(0xF7)
            s = self.partial.rfind(0xF0, 0, e)
            if s >= 0:
                out.append(bytes(self.partial[s:e + 1]))
            del self.partial[:e + 1]
        return out

    def close(self):
        if self.fd < 0:
            return
        os.write(self.stop_w, b'x')
        self.reader.join()
        for fd in (self.fd, self.stop_r, self.stop_w):
            os.close(fd)
        self.fd = -1

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()
