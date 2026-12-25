"""The original's presets (.prst) as waveod records, one file each: OUT/NNN.wp, NNN from the file's name.
    preset-converter.py FIRMWARE OUT FILES...      then on the box: wavebox-x32 --data .. --store .. --import OUT/*.wp
"""
import os
import sys

sys.path.insert(0, os.path.join(os.environ.get('GP150_DIR') or os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'waveod-gp150'),
                                'tools', 'gp150'))
import presets                                              # noqa: E402

firmware, out, files = sys.argv[1], sys.argv[2], sys.argv[3:]
with open(firmware, 'rb') as f:
    lib = presets.Library(f.read())
names = presets.effect_names(firmware)
for k in range(20):     # the pedal's User IR k+1: wavebox-x32's --ir has it as 0x101+k, at whatever place in the list
    lib.models[presets.MENU_CAB, 0x0a100000 + k] = (255, 0x101 + k)
os.makedirs(out, exist_ok=True)
for path, n in zip(files, presets.places(files)):
    data = presets.read(path)
    record, lost = presets.convert(data, lib)
    with open(os.path.join(out, '%03d.wp' % (n + 1)), 'wb') as f:
        f.write(record)
    name, bpm, chain = presets.parse(data)
    on = [names.get((presets.BLOCKS.index(b), i), '?') for b, o, i in chain if o and i != presets.NONE]
    print('%03d %-14s %s%s' % (n + 1, name, ', '.join(on), '   OFF here: ' + ', '.join(lost) if lost else ''))
