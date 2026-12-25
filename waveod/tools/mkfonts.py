"""Rasterize the UI fonts (Barlow Semi Condensed, SIL OFL 1.1) into LVGL C fonts.

Needs Node.js (runs lv_font_conv through npx). Output: src/ui/fonts/*.c and the GP-150's src/ui/gp150/fonts/*.c (GP150_DIR, else ../waveod-gp150), then commit them, so that a
normal build does not need Node.

    python tools/mkfonts.py [font_name ...]
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, 'assets', 'fonts', 'src')
OUT = os.path.join(ROOT, 'src', 'ui', 'fonts')
CONV = 'lv_font_conv@1.5.3'

TEXT = '0x20-0x7E,0xA0-0xFF,0x2013,0x2212'
HERO = '0x20,0x2D,0x30-0x39,0x41-0x5A'
NOTE = '0x23,0x2D,0x41-0x47'                         # tuner: note letters, sharp, dash
BACK = TEXT + ',0x2039'                              # + the back chevron (top bar, hints)

# name, weight, size, ranges
FONTS = [
    ('font_label_14', 'SemiBold', 14, BACK),
    ('font_tag_15', 'Bold', 15, TEXT),
    ('font_body_16', 'Medium', 16, TEXT),
    ('font_value_20', 'SemiBold', 20, BACK),
    ('font_value_26', 'SemiBold', 26, TEXT),
    ('font_letter_26', 'Bold', 26, TEXT),
    ('font_title_40', 'SemiBold', 40, TEXT),
    ('font_hero_76', 'Bold', 76, HERO),
    ('font_note_140', 'Bold', 140, NOTE),
]

# the GP-150's screen (320 x 240), sizes of its approved drawings; output in the GP-150's src/ui/gp150/fonts
GP150_FONTS = [
    ('gp_tag_10', 'SemiBold', 10, TEXT),
    ('gp_label_11', 'Bold', 11, TEXT),
    ('gp_body_13', 'Medium', 13, TEXT),
    ('gp_bold_13', 'Bold', 13, TEXT),
    ('gp_text_15', 'SemiBold', 15, TEXT),
    ('gp_bold_16', 'Bold', 16, TEXT),
    ('gp_value_20', 'Bold', 20, TEXT),
    ('gp_value_25', 'Bold', 25, TEXT),
    ('gp_title_27', 'Bold', 27, TEXT),
    ('gp_hero_58', 'Bold', 58, HERO),
]


def main():
    only = sys.argv[1:]
    npx = shutil.which('npx') or shutil.which('npx.cmd')
    if not npx:
        sys.exit('npx (Node.js) not found')
    gp150 = os.path.join(os.environ.get('GP150_DIR') or os.path.join(ROOT, '..', 'waveod-gp150'), 'src', 'ui', 'gp150', 'fonts')
    os.makedirs(OUT, exist_ok=True)
    os.makedirs(gp150, exist_ok=True)
    for name, weight, size, ranges in FONTS + GP150_FONTS:
        if only and name not in only:
            continue
        ttf = os.path.join(SRC, 'BarlowSemiCondensed-%s.ttf' % weight)
        out = os.path.join(gp150 if name.startswith('gp_') else OUT, name + '.c')
        cmd = [npx, '--yes', CONV, '--font', ttf, '-r', ranges, '--size', str(size), '--bpp', '4',
               '--format', 'lvgl', '--no-compress', '--lv-include', 'lvgl.h', '--lv-font-name', name, '-o', out]
        subprocess.run(cmd, check=True)
        to_sdram(out)
        print('%s: %s %dpx' % (name, weight, size))


SDRAM = '#include "platform/sdram_code.h"'


def to_sdram(path):
    """the font's tables to SDRAM, not ITCM: only the main loop draws text (platform/sdram_code.h); the pragma
    goes after the lvgl.h include block"""
    s = open(path, encoding='utf-8', newline='').read()
    if SDRAM in s:
        return
    i = s.index('lvgl.h')
    k = s.index('\n', s.index('#endif', i)) + 1
    nl = '\r\n' if '\r\n' in s[:k] else '\n'
    open(path, 'w', encoding='utf-8', newline='').write(s[:k] + SDRAM + nl + s[k:])


if __name__ == '__main__':
    main()
