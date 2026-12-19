// src/proto/controls.ts against studio/waveod_studio/controls.py (tests/gen_golden_controls.py).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import * as C from '../src/proto/controls.ts';
import { Preset } from '../src/proto/wvpreset.ts';

const hex = (s: string) => Uint8Array.from(Buffer.from(s, 'hex'));
const toHex = (b: Uint8Array) => Buffer.from(b).toString('hex');
const g = JSON.parse(readFileSync(new URL('./controls_golden.json', import.meta.url), 'utf8'));

const linkView = (l: C.Link) => ({ key: l.key, modes: l.modes, when: l.when, action: l.action, slot: l.slot, arg: l.arg, curve: l.curve, flags: l.flags, off: l.off, on: l.on });
const view = (t: C.Table | null) => t && ({ links: t.links.map(linkView), colour: t.colour, label: t.label, keymode: t.keymode, scene_colour: t.scene_colour, hex: toHex(t.encode()) });
const plain = (x: unknown) => JSON.parse(JSON.stringify(x));
const linkOf = (d: Record<string, number>) => new C.Link(d.key, d.modes, d.when, d.action, d.slot, d.arg, d.curve, d.flags, d.off, d.on);

for (const c of g.decoded) {
  test(`controls decode: ${c.name}`, () => assert.deepEqual(plain(view(C.Table.decode(hex(c.hex)))), c.view));
}

test('controls queries: of, group, midi_keys, mode_of', () => {
  const t = C.Table.decode(hex(g.base_hex))!;
  const q = g.queries;
  for (const [k, m, want] of q.of) assert.deepEqual(t.of(k, m), want, `of ${k} ${m}`);
  for (const [k, m, h, want] of q.group) assert.deepEqual(t.group(k, m, h), want, `group ${k} ${m} ${h}`);
  assert.deepEqual(t.midi_keys(), q.midi_keys);
  for (const [k, m, gl, want] of q.mode_of) assert.equal(t.mode_of(k, m, gl), want, `mode_of ${k} ${m} ${gl}`);
});

test('controls queries: the global table (inherited, runs)', () => {
  const t = C.Table.decode(hex(g.base_hex))!;
  const glob = new C.Table([
    new C.Link(C.A, C.STOMP, C.PRESS, C.FN, -1, 8), new C.Link(C.A, C.STOMP, C.HOLD, C.FN, -1, 9), new C.Link(C.B, C.ALL, C.PRESS, C.NOTHING, -1, 0),
    new C.Link(C.B, C.STOMP, C.HOLD, C.SCENE_ACT, -1, 1), new C.Link(C.C, C.ALL, C.PRESS, C.FN, -1, 10)]);
  const q = g.queries;
  for (const [k, m, want] of q.inherited) assert.deepEqual(C.inherited(t, glob, k, m), want, `inherited ${k} ${m}`);
  for (const [k, m, want] of q.runs) assert.deepEqual(plain(C.runs(t, glob, k, m).map(([l, gl]) => [linkView(l), gl])), want, `runs ${k} ${m}`);
  for (const [k, want] of q.no_global) assert.deepEqual(C.inherited(t, null, k, C.STOMP), want);
  assert.deepEqual(t.links.map(C.global_ok), q.global_ok);
  assert.deepEqual(plain([C.A, C.TOE, C.EXP1A].map((k) => linkView(C.new_link(k, C.SCENE)))), q.new_link);
  assert.equal(toHex(glob.chunk()), q.chunk);
});

test('controls from_chunk: the global table as it travels', () => {
  for (const c of g.queries.from_chunk) assert.deepEqual(plain(view(C.Table.from_chunk(hex(c.hex)))), c.view, c.hex.slice(0, 12));
});

test('controls edits: the same table after each one', () => {
  const t = C.Table.decode(hex(g.base_hex))!;
  const blocks = g.blocks.map((b: any) => new C.Block(b.slot, b.menu, b.name, b.params.map((p: any) => new C.Param(p.index, p.knob, p.name, p.min, p.max, p.step))));
  for (const e of g.edits) {
    const [k, a, b, c, d] = e.op;
    let error: string | null = null;
    try {
      if (k === 'add') t.add(linkOf(a));
      else if (k === 'set_param') C.set_param(t.links[a], blocks[b], blocks[b].params[c], d ?? undefined);
      else if (k === 'set_midi') C.set_midi(t.links[a], b);
      else if (k === 'set_simple') C.set_simple(t.links[a], b, c, d);
      else if (k === 'own') t.own(a, b);
      else if (k === 'remove') t.remove(a, b);
      else if (k === 'set_mode') t.set_mode(a, b, c);
      else if (k === 'label') t.label[a] = b;
      else if (k === 'colour') t.colour[a] = b;
      else if (k === 'scene_colour') t.scene_colour[a] = b;
    } catch (x) {
      assert.ok(x instanceof RangeError);
      error = 'full';
    }
    assert.equal(error, e.error, JSON.stringify(e.op));
    assert.deepEqual(plain(view(t)), e.view, JSON.stringify(e.op));
  }
});

test('controls: a full table refuses add and own, but not a link of every mode', () => {
  const t = new C.Table(Array.from({ length: 48 }, (_, i) => new C.Link(C.A, C.STOMP, C.PRESS, C.FN, -1, 1 + (i % 5))));
  const res = g.full.map((f: { op: string }) => {
    try { if (f.op === 'add') t.add(new C.Link()); else t.own(0, f.op === 'own' ? C.PRESET : C.STOMP); return null; } catch { return 'full'; }
  });
  assert.deepEqual(res, g.full.map((f: { error: string | null }) => f.error));
});

test('controls describe: the table and the blocks', () => {
  for (const d of g.describes) {
    let got: unknown;
    try {
      const r = C.parse_describe(hex(d.hex));
      got = { index: r.index, origin: r.origin, table: view(r.table), blocks: r.blocks.map((b) => ({ slot: b.slot, menu: b.menu, name: b.name, params: b.params.map((p) => ({ index: p.index, knob: p.knob, name: p.name, min: p.min, max: p.max, step: p.step })) })) };
    } catch { got = { error: true }; }
    assert.deepEqual(plain(got), d.view, d.name);
  }
});

test('controls: link_param and quantize', () => {
  const blocks = g.blocks.map((b: any) => new C.Block(b.slot, b.menu, b.name, b.params.map((p: any) => new C.Param(p.index, p.knob, p.name, p.min, p.max, p.step))));
  for (const c of g.link_param) {
    const p = C.link_param(linkOf(c.link), blocks);
    assert.equal(p ? p.index : null, c.param, JSON.stringify(c.link));
    if (p) assert.equal(blocks.find((b: C.Block) => b.params.includes(p)).slot, c.of_block);
  }
  for (const [mn, mx, st, v, want] of g.quantize) assert.equal(new C.Param(0, 0, '', mn, mx, st).quantize(v), want, `${mn} ${mx} ${st} ${v}`);
});

test('a preset keeps a control table as its chunk 11', () => {
  const p = Preset.decode(hex('57500100'));
  p.set_controls(C.Table.decode(hex(g.base_hex))!);
  assert.equal(toHex(p.encode()), g.preset_hex);
});
