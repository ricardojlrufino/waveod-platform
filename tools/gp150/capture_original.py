"""Screenshots of every screen of the official GP-150 V1.1.1 interface, run in emulation (core/uiemu.py), as a
reference for the own firmware: .local/gp150/original_screens/*.png (not in git) and docs/gp150/original_screens.md.

    .local/venv/bin/python tools/gp150/capture_original.py     (from the repository root)

Each group boots afresh, so one screen's state does not reach the next. A screen's pages and sub-screens are the
ones PARA (key 10) leads to.
"""
import os
import sys

from core.project import GP150                             # noqa: E402
from core.uiemu import UiEmu                               # noqa: E402
import paths                                               # noqa: E402

DOCS = os.path.join(paths.REPO, 'docs', 'gp150')
OUT = os.path.join(paths.LOCAL, 'original_screens')
PARA, DRUM, GLOBAL, SAVE, EDIT, FOOT_B = 10, 0, 2, 3, 4, 9
ITEMS = ('input-output', 'usb', 'global-eq', 'tap', 'exp-calibrate', 'footswitch', 'bluetooth', 'auto-save', 'display',
         'exp-fs', 'midi', 'auto-cab-match', 'factory-reset', 'about')       # Global Settings, in the order of E0
BLOCKS = ('painel', 'nr', 'pre', 'wah', 'dst', 'ns', 'amp', 'cab', 'eq', 'mod', 'dly', 'rvb', 'vol')

project = GP150.open(paths.OFFICIAL)
index = []                                                 # (section, how to get there, files)
failed = []


def fresh():
    e = UiEmu(project)
    e.run_to(1)
    return e


class Group:
    def __init__(self, title, how):
        self.files, self.seen = [], set()
        index.append((title, how, self.files))

    def snap(self, e, name):
        """the screen, unless this group already has it"""
        e.advance(600)
        image = e.rgb()
        if image in self.seen:
            return False
        self.seen.add(image)
        e.png(os.path.join(OUT, name + '.png'))
        self.files.append(name)
        return True

    def pages(self, e, name, most=6):
        self.snap(e, name)
        for k in range(2, most + 1):
            e.tap(PARA)
            if not self.snap(e, '%s-p%d' % (name, k)):
                break

    def values(self, e, name, encoder, way=1, most=4):
        """what an encoder of this screen goes through"""
        for k in range(1, most + 1):
            e.turn(encoder, way)
            if not self.snap(e, '%s-e%d-%d' % (name, encoder, k)):
                break


def group(title, how, run):
    g = Group(title, how)
    try:
        e = fresh()
        run(g, e)
    except Exception as ex:                                # an address the emulator lacks: the rest still goes
        failed.append('%s: %s' % (title, ex))
    print('%-24s %d' % (title, len(g.files)), flush=True)


def goto(screen):
    return lambda e: e.call(0x2a904, screen, 0)


def one(name, enter, pages=True, most=6, settle=0):
    def run(g, e):
        enter(e)
        e.advance(settle)
        if pages:
            g.pages(e, name, most)
        else:
            g.snap(e, name)
    return run


def home(g, e):
    g.snap(e, 'inicial')
    e.tap(FOOT_B, hold_ms=2000)
    g.snap(e, 'inicial-stomp')


def chain(g, e):
    e.tap(EDIT)
    for i, block in enumerate(BLOCKS):
        if i:
            e.turn(0, 1)
        g.pages(e, 'cadeia-%02d-%s' % (i, block))
        g.pages(e, 'cadeia-%02d-%s' % (i, block), most=1)


def global_item(n, name):
    def run(g, e):
        e.tap(GLOBAL)
        for _ in range(n):
            e.turn(0, 1)
        g.pages(e, 'global-%02d-%s' % (n + 1, name))
        if name in ('footswitch', 'exp-fs', 'display'):
            e2 = fresh()
            e2.tap(GLOBAL)
            for _ in range(n):
                e2.turn(0, 1)
            for encoder in (1, 2, 3):
                g.values(e2, 'global-%02d-%s' % (n + 1, name), encoder, -1 if name == 'display' else 1)
    return run


def main():
    os.makedirs(OUT, exist_ok=True)
    group('Splash', 'boot', one('abertura', goto(0x00), pages=False, settle=2500))
    group('Home screen', 'boot; stomp = footswitch B held', home)
    group('Editing the chain', 'EDIT key; E0 = block (0 = global panel), PARA = page', chain)
    group('Managing the chain', 'screen 0x05', one('gerenciar-cadeia', goto(0x05), pages=False))
    for n, name in enumerate(ITEMS):
        group('Global: %s' % name, 'GLOBAL key, E0 to the item, PARA', global_item(n, name))
    group('Save', 'SAVE key', one('salvar', lambda e: e.tap(SAVE), pages=False))
    group('Preset settings', 'screen 0x03', one('preset-settings', goto(0x03)))
    group('EXP settings', 'screen 0x04', one('exp-settings', goto(0x04)))
    group('EXP calibration', 'screen 0x0E', one('exp-calibracao', goto(0x0e), most=4))
    group('Drum machine', 'DRUM key held', one('drum', lambda e: e.tap(DRUM, hold_ms=2000)))
    group('Looper', 'both footswitches held', one('looper', lambda e: e.tap((8, 9), hold_ms=2200)))
    group('Tuner', 'both footswitches', one('afinador', lambda e: e.tap((8, 9)), pages=False))
    group('Factory reset', 'screen 0x0F', one('reset-de-fabrica', goto(0x0f), pages=False))
    group('Test mode', 'screen 0x12', one('modo-de-teste', goto(0x12), pages=False))

    with open(os.path.join(DOCS, 'original_screens.md'), 'w', encoding='utf-8') as f:
        f.write('# Screens of the original GP-150 firmware (V1.1.1)\n\n'
                'Reference for the own firmware. Generated in emulation by `tools/gp150/capture_original.py` (the unchanged '
                'official application, no pedal): values, battery level and meters are those of a freshly reset unit, and '
                'an absurd number or an empty field comes from hardware the emulator does not have.\n\n'
                'The images are not in git (they age quickly): run the script to write them to '
                '`.local/gp150/original_screens/`. Screen texts are the original\'s.\n')
        for title, how, files in index:
            if not files:
                continue
            f.write('\n## %s\n\n%s\n\n' % (title, how))
            for name in files:
                f.write('![%s](../../.local/gp150/original_screens/%s.png) ' % (name, name))
            f.write('\n')
        if failed:
            f.write('\n## Not captured\n\n' + ''.join('- %s\n' % s for s in failed))
    print(sum(len(files) for _, _, files in index), 'images;', len(failed), 'failures')
    for s in failed:
        print('  ', s)


if __name__ == '__main__':
    main()
