"""The emulated waveod GP-150 on a photo of the pedal, in a browser window (python-webui: the page calls Python).

    .local/venv/bin/pip install webui2
    .local/venv/bin/python tools/gp150/web_waveod.py IMAGE.bin ELF [--photo FILE]

The photo is a product picture and stays out of git: put it at .local/gp150/gp150.webp (1200 x 812, front
view). The machine is the one of live_waveod.py. Mouse and keys are listed under the pedal in the window. Every key
reaches the firmware; what it does with it is up to the firmware. The EXP pedal is not emulated.
"""
import argparse
import base64
import io
import json
import os
import threading
import time

from PIL import Image, ImageDraw
from webui import webui

from emu_bridge import Bridge
from live_waveod import Machine
import paths

HERE = os.path.dirname(os.path.abspath(__file__))


class App:
    def __init__(self, image, elf, editor=None):
        self.image, self.elf, self.editor = image, elf, editor
        self.vol, self.machine, self.stale = 40, None, True
        self.win = webui.Window()
        for name in ('press', 'release', 'turn', 'volume', 'restart', 'ready'):
            self.win.bind(name, getattr(self, name))
        self.restart()

    def restart(self, e=None):
        if self.machine:
            self.machine.stop = True
        self.machine = Machine(self.image, self.elf)
        self.machine.vol, self.stale = self.vol, True
        self.machine.editor = self.editor
        self.machine.start()

    def ready(self, e):                                    # the page (re)loaded: send everything again
        self.stale = True

    def press(self, e):
        keys = set(e.get_string())
        self.machine.held = self.machine.held | keys
        self.machine.tapped = self.machine.tapped | keys

    def release(self, e):
        self.machine.held = self.machine.held - set(e.get_string())

    def turn(self, e):
        encoder, steps = e.get_string().split()
        self.machine.turns.put((int(encoder), int(steps)))

    def volume(self, e):
        self.vol = self.machine.vol = int(e.get_string())

    def feed(self):
        """screen, LEDs and status to the page, only what changed"""
        sent = None
        while True:
            time.sleep(0.03)
            m = self.machine
            if self.stale:
                self.stale, sent, frame = False, None, None
            if m.gram and (m, m.frame) != frame:
                frame = (m, m.frame)
                self.win.send_raw('screen', bytearray(m.gram))
            state = (m.leds, m.status)
            if state != sent:
                sent = state
                self.win.run('state(%d, %s)' % (m.leds, json.dumps(m.status)))


def cut_out(photo):
    """the photo as a PNG with its white background transparent: what is white and reaches the border"""
    im = Image.open(photo).convert('RGBA')
    w, h = im.size
    for at in ((0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1), (w // 2, 0), (w // 2, h - 1)):
        if im.getpixel(at)[3]:
            ImageDraw.floodfill(im, at, (0, 0, 0, 0), thresh=60)
    out = io.BytesIO()
    im.save(out, 'PNG')
    return out.getvalue()


def page(photo):
    with open(os.path.join(HERE, 'web', 'pedal.html'), encoding='utf-8') as f:
        html = f.read()
    return html.replace('PHOTO', 'data:image/png;base64,' + base64.b64encode(cut_out(photo)).decode())


if __name__ == '__main__':
    a = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    a.add_argument('image')
    a.add_argument('elf')
    a.add_argument('--photo', default=os.path.join(paths.LOCAL, 'gp150.webp'))
    a.add_argument('--server', action='store_true', help='only serve the page and print its address')
    a.add_argument('--editor', type=int, metavar='PORT', help='serve the web editor on this port (emu_bridge.py)')
    args = a.parse_args()
    html = page(args.photo)
    webui.set_config(webui.Config.ui_event_blocking, True)  # press and release stay in order
    app = App(args.image, args.elf, Bridge(args.editor) if args.editor else None)
    threading.Thread(target=app.feed, daemon=True).start()
    if args.server:
        print(app.win.start_server(html), flush=True)
    else:
        app.win.set_size(1200, 900)
        if not app.win.show(html):
            raise SystemExit('no browser window could be opened (try --server)')
    webui.wait()
