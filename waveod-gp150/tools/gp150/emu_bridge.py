"""The web editor on the emulated pedal: a WebSocket server on this computer only, each binary message one SysEx of the emulated USB
MIDI port. The page: wavebox-web with ?demo=ws://127.0.0.1:8766 (web_waveod.py --editor 8766)."""
import base64
import hashlib
import queue
import socket
import struct
import threading

import emu_usb

BOOT_MS = 1500                                              # before the computer enumerates the pedal


class Bridge:
    def __init__(self, port):
        self.inbox, self.client, self.lock = queue.Queue(), None, threading.Lock()
        self.host = self.pedal = None
        self.server = socket.create_server(('127.0.0.1', port))
        threading.Thread(target=self._accept, daemon=True).start()

    # ---------------------------------------------------------------- the emulator's thread
    def tick(self, pedal, sym, ms):
        """`ms` = emulated time: what the page sent goes into the pedal, what the pedal sent goes to the page"""
        if pedal is not self.pedal:
            if ms < BOOT_MS:
                return
            self.pedal, self.host = pedal, emu_usb.Host(pedal, sym)
            self.host.enumerate()
        while not self.inbox.empty():
            self.host.send(self.inbox.get())
        self.host.receive()
        rx = self.host.rx
        while 0xf7 in rx:
            end = rx.index(0xf7) + 1
            self._write(bytes(rx[:end]))
            del rx[:end]

    # ---------------------------------------------------------------- the page's side (RFC 6455, one client)
    def _write(self, data, opcode=2):
        n = len(data)
        head = bytes((0x80 | opcode, n)) if n < 126 else bytes((0x80 | opcode, 126)) + struct.pack('>H', n)
        with self.lock:
            if self.client:
                try:
                    self.client.sendall(head + data)
                except OSError:
                    self.client = None

    def _accept(self):
        while True:
            conn, _ = self.server.accept()
            threading.Thread(target=self._serve, args=(conn,), daemon=True).start()

    def _serve(self, conn):
        f = conn.makefile('rb')
        headers = {}
        while (line := f.readline().decode('latin-1').strip()):
            name, _, value = line.partition(':')
            headers[name.lower()] = value.strip()
        origin = headers.get('origin', '')
        local = not origin or origin.split('//')[-1].split(':')[0] in ('localhost', '127.0.0.1')
        if 'sec-websocket-key' not in headers or not local:
            conn.close()
            return
        accept = base64.b64encode(hashlib.sha1((headers['sec-websocket-key'] +
                                                '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest())
        conn.sendall(b'HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n'
                     b'Sec-WebSocket-Accept: ' + accept + b'\r\n\r\n')
        with self.lock:
            self.client = conn
        message = b''
        while len(head := f.read(2)) == 2:
            fin, opcode, n = head[0] & 0x80, head[0] & 15, head[1] & 127
            if n >= 126:
                n = int.from_bytes(f.read(2 if n == 126 else 8), 'big')
            if n > 1 << 16:
                break
            mask = f.read(4)
            data = bytes(b ^ mask[i & 3] for i, b in enumerate(f.read(n)))
            if opcode == 8:
                break
            if opcode == 9:
                self._write(data, 10)
            elif opcode < 8:
                message += data
                if fin:
                    self.inbox.put(message)
                    message = b''
        with self.lock:
            if self.client is conn:
                self.client = None
        conn.close()
