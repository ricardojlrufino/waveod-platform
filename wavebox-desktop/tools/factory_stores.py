#!/usr/bin/env python3
"""The factory stores of waveod-desktop, in factory/: each pedal's factory presets in a new store.

    gp150.bin       the 100 presets of the GP-150 / 180 (48 kHz): section 'f' of the pedal's update file, 2 KB each,
                    written as .prst and brought in with --import
    matribox.bin    the 120 presets and the cabinets of the Matribox II Pro (44.1 kHz): --factory

They hold the makers' content.

    python3 -I tools/factory_stores.py gp150 FIRMWARE.bin --htfw DIR --vfx DIR
    python3 -I tools/factory_stores.py matribox FIRMWARE.bin

DIR of --htfw is fx-studio's devices/fx-valeton-gp150 (its core/htfw.py opens the file); DIR of --vfx has the .vfx
effects and CAB/.
"""
import argparse
import os
import re
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
COUNT, STRIDE = 100, 0x800
BLOCKS, KNOBS = 12, 15


def records(firmware, htfw_dir):
    sys.path.insert(0, htfw_dir)
    from core import htfw
    with open(firmware, 'rb') as f:
        fw = htfw.Firmware(f.read())
    section = [s for s in fw.sections if s.tag == 'f']
    if not section or section[0].len < COUNT * STRIDE:
        sys.exit('%s: no factory presets (section f)' % firmware)
    data = fw.body[section[0].off:section[0].off + section[0].len]
    return [data[i * STRIDE:(i + 1) * STRIDE] for i in range(COUNT)]


def prst(r):
    """a factory record as the .prst that platform/desktop/gp150_prst.c reads"""
    chain = r[0x24:0x24 + BLOCKS]
    if r[:2] != b'\xa5\x5a' or sorted(chain) != list(range(BLOCKS)):
        sys.exit('not a factory preset record')
    volume, bpm = struct.unpack_from('<HH', r, 0x1a)
    on = struct.unpack_from('<H', r, 0x20)[0]
    d = bytearray(1128)
    struct.pack_into('<I', d, 0, 0x04643011)
    struct.pack_into('<HB', d, 0x24, bpm, volume)
    d[0x2c:0x3c] = r[0x0a:0x1a].split(b'\0')[0].ljust(16, b'\0')
    d[0x78:0x78 + BLOCKS] = chain
    for b in range(BLOCKS):
        at = 0x84 + 0x44 * b
        struct.pack_into('<II', d, at, on >> b & 1, struct.unpack_from('<I', r, 0x30 + 4 * b)[0])
        d[at + 8:at + 8 + 4 * KNOBS] = r[0x60 + 4 * KNOBS * b:0x60 + 4 * KNOBS * (b + 1)]
    return bytes(d)


def start(program, tmp, options):
    """the program until it is ready, then stopped: what it said"""
    for d in ('config', 'data', 'irs', 'nam', 'none'):
        os.mkdir(os.path.join(tmp, d))
    command = [program, '--irs', os.path.join(tmp, 'irs'), '--nam', os.path.join(tmp, 'nam'), '--card', 'none',
               '--no-window', '--ws', '18765', '--web-port', '18766'] + options
    # its own settings, so that the ones of who runs this are not read or written; stdbuf: each line as it is said
    env = dict(os.environ, XDG_CONFIG_HOME=os.path.join(tmp, 'config'), XDG_DATA_HOME=os.path.join(tmp, 'data'))
    p = subprocess.Popen(['stdbuf', '-oL'] + command, env=env, text=True, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT)
    said = []
    for line in p.stdout:
        said.append(line.rstrip())
        if line.startswith('ready:'):
            break
    p.terminate()
    p.communicate(timeout=30)
    if not said or not said[-1].startswith('ready:'):
        sys.exit('\n'.join(said + ['failed: the program did not start']))
    return said


def main():
    a = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    a.add_argument('pedal', choices=('gp150', 'matribox'))
    a.add_argument('firmware')
    a.add_argument('--htfw', help='gp150 only')
    a.add_argument('--vfx', help='gp150 only')
    a.add_argument('--program', default=os.path.join(HERE, '../build/desktop/waveod-desktop'))
    a.add_argument('--out', help='default: factory/PEDAL.bin')
    o = a.parse_args()
    if o.pedal == 'gp150' and not (o.htfw and o.vfx):
        a.error('gp150 takes --htfw and --vfx')
    out = os.path.abspath(o.out or os.path.join(HERE, '../factory', o.pedal + '.bin'))
    os.makedirs(os.path.dirname(out), exist_ok=True)
    new = out + '.new'
    if os.path.exists(new):
        os.remove(new)
    with tempfile.TemporaryDirectory() as tmp:
        options = ['--store', new]
        if o.pedal == 'gp150':
            options += ['--rate', '48000', '--vfx', os.path.abspath(o.vfx)]
            for i, r in enumerate(records(o.firmware, os.path.abspath(o.htfw))):
                name = re.sub(r'[^A-Za-z0-9 _.-]', '_', r[0x0a:0x1a].split(b'\0')[0].decode('latin1'))
                path = os.path.join(tmp, '%03d-%s.prst' % (i + 1, name))
                with open(path, 'wb') as f:
                    f.write(prst(r))
                options += ['--import', path]
        else:
            options += ['--rate', '44100', '--factory', os.path.abspath(o.firmware), '--vfx', os.path.join(tmp, 'none')]
        said = start(os.path.abspath(o.program), tmp, options)
    if o.pedal == 'gp150':
        done = [s for s in said if s.startswith('import:')]
        if len(done) != COUNT:
            sys.exit('\n'.join(said + ['failed: %d of %d presets imported' % (len(done), COUNT)]))
        for s in done:
            if 'left out' in s:
                print(s)
    elif any('no factory presets' in s for s in said):
        sys.exit('\n'.join(said))
    os.replace(new, out)
    print(out)


if __name__ == '__main__':
    main()
