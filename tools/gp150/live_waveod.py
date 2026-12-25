"""The waveod GP-150 image running in emulation, in a window: its screen, the footswitches, the encoders and VOL.

    .local/venv/bin/python tools/gp150/live_waveod.py IMAGE.bin ELF [--scale 3]

The firmware is the real one (tools/gp150/emu_waveod.py); there is no sound, an audio block is only fed now and then so
that the firmware sees the audio running. Times and DSP load on its screen mean nothing here.
Keys: q/w = turn E0, Enter = press E0 (hold it for the long press; a click on the screen too), Backspace = BACK,
e/r t/y u/i = E1..E3, arrows = footswitches A / B, space = both (1 s: back to the update mode), wheel = E0 (shift: E1),
F5 = boot again (reads the files again).
"""
import argparse
import queue
import struct
import threading
import time
import tkinter as tk

import emu_waveod as emu                                   # same folder; it puts the package on the path
from core import uiemu

try:
    import numpy as np
except ImportError:                                   # works without it, just with a slower redraw
    np = None

FEET = {'a': (emu.GPIO3, 2), 'b': (emu.GPIO3, 3), 'p': (emu.GPIO2, 26)}     # footswitches and E0's button
BACK = 'k'                                                 # BACK is on the shift register, as the next five
SHIFT = {'D': 0, 'T': 1, 'G': 2, 'S': 3, 'E': 4, BACK: 5}   # DRUM, BT, GLOBAL, SAVE, EDIT, BACK
KEYS = {'Left': 'a', 'Right': 'b', 'space': 'ab', 'Return': 'p', 'BackSpace': BACK}
AUDIO_MS = 1500                                            # the firmware has started the audio by then
HOLD_MS = 60                                               # a press lasts at least this long for the firmware
ENCMAP = {'q': (0, -1), 'w': (0, 1), 'e': (1, -1), 'r': (1, 1), 't': (2, -1), 'y': (2, 1), 'u': (3, -1), 'i': (3, 1)}


def frame_ppm(gram, scale):
    if np is not None:
        p = np.frombuffer(bytes(gram), '<u2').reshape(uiemu.H, uiemu.W)
        rgb = np.dstack((((p >> 11) & 31) << 3, ((p >> 5) & 63) << 2, (p & 31) << 3)).astype(np.uint8)
        if scale > 1:
            rgb = rgb.repeat(scale, 0).repeat(scale, 1)
        data = rgb.tobytes()
    else:
        out = bytearray(uiemu.W * uiemu.H * 3)
        for i, v in enumerate(struct.unpack('<%dH' % (uiemu.W * uiemu.H), bytes(gram))):
            out[3 * i:3 * i + 3] = bytes(((v >> 11) << 3, ((v >> 5) & 63) << 2, (v & 31) << 3))
        data, scale = bytes(out), 1                   # Tk zooms instead
    return b'P6 %d %d 255\n' % (uiemu.W * scale, uiemu.H * scale) + data


class Machine(threading.Thread):
    def __init__(self, image, elf):
        super().__init__(daemon=True)
        self.image, self.elf = image, elf
        self.turns = queue.Queue()
        self.held, self.tapped = set(), set()              # footswitches down now / pressed since the last look
        self.vol = 40
        self.leds = 0x3f                                   # footswitch LEDs, a clear bit is lit
        self.gram, self.frame, self.status, self.stop = None, 0, 'boot...', False
        self.editor = None                                  # emu_bridge.Bridge: the web editor

    def run(self):
        try:
            with open(self.image, 'rb') as f:
                image = f.read()
            sym = emu.symbols(self.elf)
            p = emu.Pedal(image)
            p.replace_clocks(sym)
            p.audio = False
            down = {}                                      # foot -> emulated time it went down
            wall, start, shown = time.time(), p.cycles, -1
            self.status = 'rodando'
            while not self.stop and not p.reset:
                now = p.cycles // emu.MS
                for foot in self.held | self.tapped:
                    down.setdefault(foot, now)
                self.tapped = set()
                for foot in [f for f, t in down.items() if f not in self.held and now - t >= HOLD_MS]:
                    del down[foot]
                p.keys = {FEET[f] for f in down if f in FEET}
                p.shift_down = sum(1 << SHIFT[f] for f in down if f in SHIFT)
                while not self.turns.empty():
                    e, steps = self.turns.get()
                    p.enc[e] += 4 * steps
                p.pot = self.vol * 4095 // 100
                p.run(20, sym)
                if self.editor:
                    self.editor.tick(p, sym, p.cycles // emu.MS)
                if 'led_byte' in sym:
                    self.leds = p.uc.mem_read(sym['led_byte'], 1)[0]
                # not by NVIC_ISER: the emulation keeps only its last write, and USB's takes the audio's bit away
                if not p.reset and now >= AUDIO_MS:
                    p.audio_block(sym)
                del p.writes[:]                            # the log the checks use: not needed here
                del p.screen.sent[:-1]
                if p.transfers != shown:
                    shown, self.frame = p.transfers, self.frame + 1
                    self.gram = emu.struct.pack('<%dH' % len(p.screen.pixels), *p.screen.pixels)
                ahead = (p.cycles - start) / emu.MS / 1000 - (time.time() - wall)
                if ahead > 0:
                    time.sleep(ahead)
                else:
                    wall, start = time.time(), p.cycles
            if p.reset:
                self.status = 'o firmware reiniciou no modo de atualização (F5 liga de novo)'
        except BaseException as ex:                        # SystemExit too: the emulator reports with it
            self.status = 'parou: %s' % ex
            raise


class Window:
    def __init__(self, image, elf, scale):
        self.image, self.elf, self.scale = image, elf, scale
        self.root = tk.Tk()
        self.root.title('GP-150 waveod (emulado)')
        self.root.configure(bg='#202020')
        w, h = 320 * scale, 240 * scale
        self.canvas = tk.Canvas(self.root, width=w, height=h, bg='black', highlightthickness=0)
        self.canvas.pack(padx=8, pady=(8, 4))
        self.picture = self.canvas.create_image(0, 0, anchor='nw')
        self.machine, self.frame, self.jobs = None, -1, {}

        encs = self.row()
        for e, name in enumerate(('E0 (girar)', 'E1', 'E2', 'E3')):
            cell = tk.Frame(encs, bg='#202020')
            cell.pack(side='left', expand=True)
            tk.Button(cell, text='-', width=3, repeatdelay=300, repeatinterval=60,
                      command=lambda e=e: self.turn(e, -1)).pack(side='left')
            tk.Label(cell, text=name, fg='#ccc', bg='#202020').pack(side='left', padx=6)
            tk.Button(cell, text='+', width=3, repeatdelay=300, repeatinterval=60,
                      command=lambda e=e: self.turn(e, 1)).pack(side='left')
        nav = self.row()
        for label, which in (('E0: apertar (segurar = liga/desliga)', 'p'), ('BACK', BACK)):
            self.button(nav, label, which)
        feet = self.row()
        for label, which in (('Pé A: liga / desliga', 'a'), ('A + B (segurar 1 s)', 'ab'), ('Pé B: próximo', 'b')):
            self.button(feet, label, which)
        bottom = self.row()
        self.vol = tk.Scale(bottom, from_=0, to=100, orient='horizontal', label='VOL', length=w // 2, fg='#ccc',
                            bg='#202020', highlightthickness=0, command=self.set_vol)
        self.vol.set(40)
        self.vol.pack(side='left')
        tk.Button(bottom, text='Reiniciar (F5)', command=self.restart).pack(side='right')
        self.status = tk.Label(self.root, fg='#9cf', bg='#202020', anchor='w')
        self.status.pack(fill='x', padx=8, pady=(0, 8))

        self.root.bind('<KeyPress>', self.key_down)
        self.root.bind('<KeyRelease>', self.key_up)
        self.root.bind('<F5>', lambda ev: self.restart())
        for button, steps in (('<Button-4>', 1), ('<Button-5>', -1)):
            self.canvas.bind(button, lambda ev, s=steps: self.turn(1 if ev.state & 1 else 0, s))
        self.hold_on(self.canvas, 'p')
        self.restart()
        self.redraw()

    def button(self, parent, label, which):
        b = tk.Button(parent, text=label, height=2)
        b.pack(side='left', expand=True, fill='x', padx=3)
        self.hold_on(b, which)

    def hold_on(self, widget, which):
        widget.bind('<ButtonPress-1>', lambda ev: self.press(which))
        widget.bind('<ButtonRelease-1>', lambda ev: self.release(which))

    def row(self):
        f = tk.Frame(self.root, bg='#202020')
        f.pack(fill='x', padx=8, pady=3)
        return f

    def restart(self):
        if self.machine:
            self.machine.stop = True
        self.machine, self.frame = Machine(self.image, self.elf), -1
        self.machine.vol = int(self.vol.get())
        self.machine.start()

    def turn(self, e, steps):
        self.machine.turns.put((e, steps))

    def set_vol(self, v):
        if self.machine:
            self.machine.vol = int(v)

    def press(self, which):
        self.machine.held = self.machine.held | set(which)
        self.machine.tapped = self.machine.tapped | set(which)

    def release(self, which):
        self.machine.held = self.machine.held - set(which)

    def key_down(self, ev):
        k = ev.keysym
        job = self.jobs.pop(k, None)
        if job:                                            # auto-repeat sends release + press: still held
            self.root.after_cancel(job)
        feet = KEYS.get(k)
        if feet:
            self.press(feet)
        elif k in ENCMAP:
            self.turn(*ENCMAP[k])

    def key_up(self, ev):
        feet = KEYS.get(ev.keysym)
        if feet:
            self.jobs[ev.keysym] = self.root.after(40, lambda: self.release(feet))

    def redraw(self):
        m = self.machine
        if m.gram and m.frame != self.frame:
            self.frame = m.frame
            self.img = tk.PhotoImage(data=frame_ppm(m.gram, self.scale), format='PPM')
            self.canvas.itemconfigure(self.picture, image=self.img)
        self.status.configure(text=m.status)
        self.root.after(30, self.redraw)


if __name__ == '__main__':
    a = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    a.add_argument('image')
    a.add_argument('elf')
    a.add_argument('--scale', type=int, default=3)
    args = a.parse_args()
    Window(args.image, args.elf, args.scale).root.mainloop()
