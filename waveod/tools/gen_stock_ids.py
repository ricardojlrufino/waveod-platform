#!/usr/bin/env python3
"""Which of waveod's blocks is which of the original's effects: the desktop program's src/platform/desktop/stock_blocks.h
(DESKTOP_DIR, else ../wavebox-desktop), from the header comment of every port (the folders of src/blocks,
docs/stock_port.md), which names the id of the effect it was written from."""
import glob
import os
import re

SRC = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'src')
rows = {}
for path in sorted(glob.glob(os.path.join(SRC, 'blocks', '*', '*.c'))):
    if os.path.basename(os.path.dirname(path)) in ('gp150', 'clone'):
        continue
    with open(path) as f:
        text = f.read()
    ident = re.search(r'\bid (0x[0-9A-Fa-f]{8})\b', text.split('*/')[0])
    # declared in full, or by the family's macro: X_BLOCK(name_block, ...)
    block = re.findall(r'^const struct wvfx_desc (\w+) = \{|^[A-Z][A-Z0-9_]*\((\w+_block),', text, re.M)
    block = [a or b for a, b in block]
    if not ident or len(block) != 1:
        raise SystemExit(f'{path}: one block and one original id expected')
    n = int(ident[1], 16)
    if n in rows:
        raise SystemExit(f'{path}: the id of {rows[n]}')
    rows[n] = block[0]

desktop = os.environ.get('DESKTOP_DIR') or os.path.join(SRC, '..', '..', 'wavebox-desktop')
out = os.path.join(desktop, 'src', 'platform', 'desktop', 'stock_blocks.h')
with open(out, 'w') as f:
    f.write("/* tools/gen_stock_ids.py: the original's effects and the blocks ported from them */\n")
    f.writelines(f'STOCK(0x{n:08X}u, {rows[n]})\n' for n in sorted(rows))
print(f'{len(rows)} blocks: {out}')
