"""The VFX marketplace (fx-studio) for waveod-desktop, run as a child of the program. usage: market_helper.py SITEFILE.
Commands on stdin, one a line, answered by lines of JSON carrying their number:
  open SEQ DIR   the address of the store to open in the browser; while the program runs, each effect the store installs is
                 written into DIR/imported (a line per effect, numbered "n", with the number of the last "open")
It ends when stdin does. The store's page keeps the account and downloads with it (the marketplace's rules decide), as it
does to write to a pedal by MIDI; here it POSTs the file to a receiver on 127.0.0.1, which takes it only from the store's
origin and with the key of the address opened. The file is written sealed to this computer (vfx.c opens it)."""
import base64
import hashlib
import hmac
import http.server
import json
import os
import re
import secrets
import sys
import threading
import urllib.parse

TARGET = 'vfx-x86_64'
SITE = 'https://tonefx-hub.com'                 # another: WAVEOD_MARKET_SITE, or the file market_site
ALSO = ('https://tonefx-marketplace.web.app',)  # the same pages under the hosting's own name
MAX_FILE = 8 << 20                              # the storage rules refuse larger uploads


class Error(Exception):
    pass


def say(seq, **d):
    with say.lock:
        sys.stdout.write(json.dumps(dict(seq=seq, **d), ensure_ascii=False, separators=(',', ':')) + '\n')
        sys.stdout.flush()


say.lock = threading.Lock()


def build_of(data):
    """the container for this computer in a .vfx: the file itself, or a build of a JSON one"""
    if data[:4] != b'VFX\0':
        builds = json.loads(data.decode('utf-8')).get('builds') or []
        b = next((b for b in builds if b.get('target') == TARGET), None)
        if b is None:
            raise Error('no_build')
        data = base64.b64decode(b['binary']['data'])
    if data[:4] != b'VFX\0' or data[16:32].rstrip(b'\0') != TARGET.encode():
        raise Error('no_build')
    return data


# ------------------------------------------------------------------------------------------------------ the seal
def key_of(ident):
    return hmac.new(ident, b'waveod-vfx-1', hashlib.sha256).digest()


def machine_key():
    if sys.platform == 'win32':                 # what os_windows.c reads
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'SOFTWARE\Microsoft\Cryptography', 0,
                            winreg.KEY_READ | winreg.KEY_WOW64_64KEY) as k:
            return key_of(winreg.QueryValueEx(k, 'MachineGuid')[0].encode())
    for path in ('/etc/machine-id', '/var/lib/dbus/machine-id'):
        try:
            with open(path, 'rb') as f:
                return key_of(f.read().strip())
        except OSError:
            pass
    raise Error('no_machine_id')


def seal(data):
    """the file as written: "WVS1", a nonce, the data under a keystream of HMAC-SHA256, and its tag (vfx.c opens it)"""
    key, nonce = machine_key(), secrets.token_bytes(16)
    stream = b''.join(hmac.new(key, nonce + i.to_bytes(4, 'little'), hashlib.sha256).digest()
                      for i in range((len(data) + 31) // 32))
    body = bytes(a ^ b for a, b in zip(data, stream))
    return b'WVS1' + nonce + body + hmac.new(key, b'tag' + nonce + body, hashlib.sha256).digest()


def write(ident, data, folder):
    data = seal(build_of(data))
    to = os.path.join(folder, 'imported')
    os.makedirs(to, exist_ok=True)
    path = os.path.join(to, ident + '.vfx')
    with open(path + '.part', 'wb') as f:
        f.write(data)
    os.replace(path + '.part', path)


# ------------------------------------------------------------------------------------------------------ the receiver
def site(site_file):
    """the store's address: a local one to try its pages without publishing them"""
    try:
        with open(site_file) as f:
            other = f.read().strip()
    except OSError:
        other = ''
    return os.environ.get('WAVEOD_MARKET_SITE') or other or SITE


class Receiver:
    def __init__(self, site_file):
        self.site_file, self.key = site_file, secrets.token_urlsafe(32)
        self.seq, self.folder, self.count = 0, '', 0
        self.one = threading.Lock()
        receiver = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def answer(self, code, body=None):
                data = json.dumps(body).encode() if body is not None else b''
                self.send_response(code)
                origin = self.headers.get('Origin')
                if origin in receiver.origins():
                    self.send_header('Access-Control-Allow-Origin', origin)
                    self.send_header('Vary', 'Origin')
                    self.send_header('Access-Control-Allow-Methods', 'POST')
                    self.send_header('Access-Control-Allow-Headers', 'X-Waveod-Key, Content-Type')
                    self.send_header('Access-Control-Allow-Private-Network', 'true')
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def mine(self):
                """from the store, to this computer by its own name (no other name pointed at it)"""
                return self.headers.get('Origin') in receiver.origins() and \
                    self.headers.get('Host') == '127.0.0.1:%d' % self.server.server_address[1]

            def do_OPTIONS(self):                       # noqa: N802
                self.answer(204 if self.mine() else 403)

            def do_POST(self):                          # noqa: N802
                url = urllib.parse.urlsplit(self.path)
                q = dict(urllib.parse.parse_qsl(url.query))
                ident, n = q.get('id', ''), int(self.headers.get('Content-Length') or 0)
                key = self.headers.get('X-Waveod-Key', '').encode('latin1', 'replace')
                if not self.mine() or not hmac.compare_digest(key, receiver.key.encode()):
                    return self.answer(403, dict(error='refused'))
                if url.path != '/install' or not re.fullmatch(r'[a-z0-9-]{1,64}', ident) or not 0 < n <= MAX_FILE:
                    return self.answer(400, dict(error='bad_request'))
                data = self.rfile.read(n)
                with receiver.one:
                    receiver.count += 1
                    try:
                        write(ident, data, receiver.folder)
                    except (Error, OSError, ValueError, KeyError) as e:
                        why = str(e) if isinstance(e, Error) else e.__class__.__name__
                        say(receiver.seq, n=receiver.count, error=why)
                        return self.answer(422, dict(error=why))
                    say(receiver.seq, n=receiver.count, installed_now=ident, name=q.get('name', ident)[:80])
                    self.answer(200, dict(ok=True))

            def log_message(self, *_):
                pass

        self.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def origins(self):
        page = urllib.parse.urlsplit(site(self.site_file))
        return {'%s://%s' % (page.scheme, page.netloc), *ALSO}

    def url(self):
        page = site(self.site_file)
        query = urllib.parse.urlencode(dict(app=self.server.server_address[1], k=self.key, target=TARGET))
        return '%s%s#/?%s' % (page, '' if page.endswith(('.html', '/')) else '/', query)


def main():
    receiver, line = None, b''
    while True:
        data = os.read(0, 4096)
        if not data:
            return
        line += data
        while b'\n' in line:
            raw, line = line.split(b'\n', 1)
            cmd, _, rest = raw.decode('utf-8').partition(' ')
            seq, _, folder = rest.partition(' ')
            seq = int(seq or 0)
            try:
                if cmd == 'open':
                    receiver = receiver or Receiver(sys.argv[1])
                    receiver.seq, receiver.folder = seq, folder
                    say(seq, url=receiver.url())
            except (OSError, ValueError) as e:
                say(seq, error=str(e) or e.__class__.__name__)


if __name__ == '__main__':
    main()
