"""Gera src/catalog.c: efeitos, parâmetros e custo de DSP, lidos da biblioteca do firmware da GP-150.

    python3 tools/gen_catalog.py REPO_DO_WAVEOD     (rode de novo se a biblioteca de efeitos mudar)

A ordem é a da tela da pedaleira (fx.c: find_models): os efeitos agrupados por tipo.
"""
import os
import struct
import sys

REPO = sys.argv[1]
sys.path.insert(0, os.path.join(REPO, 'tools/gp150'))
import paths                                            # noqa: E402
from core import cab                                    # noqa: E402
from core.library import Entry, MAGIC                   # noqa: E402
from core.project import GP150                          # noqa: E402

fw = GP150.open(paths.BASE).fw
lib, cabs = bytes(fw.data('d')), bytes(fw.data('e'))
u32 = lambda b, o: struct.unpack_from('<I', b, o)[0]
text = lambda s: '"%s"' % ''.join(c if ' ' <= c <= '~' and c not in '"\\' else '\\%03o' % b
                                   for ch in s for b in ch.encode('utf-8') for c in [chr(b)])
fl = lambda v: '%sf' % (repr(round(v, 4)) if v != int(v) else '%d.0' % v)

menus = []
for m in range(u32(lib, 0x14)):
    found, base = [], u32(lib, 0x18 + 4 * m)
    for i in range(u32(lib, base)):
        o = u32(lib, base + 4 + 4 * i)
        if m == 3 or u32(lib, o + 0x24) != MAGIC:       # N->S: o waveod não tem modelos
            continue
        e = Entry(lib[o:o + u32(lib, o + 4)])
        if e.category == 'None' or e.name == 'None':
            continue
        same = [k for k, x in enumerate(found) if x.category == e.category]
        found.insert(same[-1] + 1 if same else len(found), e)
    menus.append(found)

params, rows, first = [], [], {}
def params_of(e):
    key = tuple((p.name, p.min, p.max, p.step, p.default, p.idx, p.f2) for p in e.params if p.idx < 15)[:12]
    if key not in first:
        first[key] = len(params)
        params.extend(key)
    return first[key], len(key)

out, spans = [], []
for m, found in enumerate(menus):
    start = len(rows)
    if m == 6:
        e = found[0]
        for k, (name, _, _) in enumerate(cab.factory(fw)):
            rows.append((u32(cabs, 0x58 + 0x48 * k + 4), name, 'Guitarra' if k < 30 else 'Acústico', e.cost) + params_of(e))
    else:
        for e in found:
            rows.append((e.id, e.name, 'Volume' if e.category.startswith('/') else e.category, e.cost) + params_of(e))
    spans.append((start, len(rows) - start))

here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
with open(os.path.join(here, 'src/catalog.c'), 'w', encoding='utf-8') as f:
    f.write('/* Gerado por tools/gen_catalog.py; não edite. */\n#include "catalog.h"\n\n')
    f.write('static const struct cat_param params[] = {\n')
    for n, a, b, s, d, i, sync in params:
        f.write('    { %s, %s, %s, %s, %s, %d, 0x%02x },\n' % (text(n), fl(a), fl(b), fl(s), fl(d), i, sync))
    f.write('};\n\nstatic const struct cat_effect effects[] = {\n')
    for i, n, t, c, p, k in rows:
        f.write('    { 0x%08x, %s, %s, params + %d, %d, %d },\n' % (i, text(n), text(t), p, k, c))
    f.write('};\n\nconst struct cat_menu cat_menus[CAT_MENUS] = {\n')
    for s, n in spans:
        f.write('    { effects + %d, %d },\n' % (s, n))
    f.write('};\n')
print([n for _, n in spans], len(rows), 'efeitos;', len(params), 'parâmetros; máx', max(r[5] for r in rows))
