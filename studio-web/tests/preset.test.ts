// src/proto/wvpreset.ts against studio/waveod_studio/wvpreset.py (tests/gen_golden_preset.py).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import * as W from '../src/proto/wvpreset.ts';

const hex = (s: string) => Uint8Array.from(Buffer.from(s, 'hex'));
const toHex = (b: Uint8Array) => Buffer.from(b).toString('hex');
const g = JSON.parse(readFileSync(new URL('./preset_golden.json', import.meta.url), 'utf8'));

/** what the Python views() gives, from the TypeScript Preset (JSON round trip: keys as strings, no undefined) */
function views(p: W.Preset) {
  return JSON.parse(JSON.stringify({
    name: p.name, style: p.style, volume: p.volume, bpm: p.bpm, main: p.main(), slots: p.slots(), chain: p.chain(), route: p.route_mode(),
    scenes: p.scenes(), mods: p.mods(), chunks: p.chunks.map(([t, b]) => [t, b.length]), hex: toHex(p.encode()),
  }));
}

for (const c of g.cases) {
  test(`preset ${c.name}: decoded and read like Python`, () => {
    const p = W.Preset.decode(hex(c.hex));
    assert.deepEqual(views(p), c.views);
    assert.equal(toHex(p.encode()) === c.hex, c.reencoded, 'encode() gives back what decode() read');
  });
}

for (const e of g.errors) {
  test(`preset refused: ${e.name}`, () => assert.throws(() => W.Preset.decode(hex(e.hex)), W.FormatError));
}

for (const run of g.edits) {
  test(`preset edits from "${run.start}": the same bytes after each one`, () => {
    const start = g.cases.find((c: { name: string }) => c.name === run.start);
    const p = W.Preset.decode(hex(start.hex));
    for (const step of run.steps) {
      const [kind, arg] = step.op;
      let error: string | null = null;
      try {
        if (kind === 'name') p.name = arg;
        else if (kind === 'style') p.style = arg;
        else if (kind === 'volume') p.volume = arg;
        else if (kind === 'scenes') p.set_scenes(arg);
        else if (kind === 'mods') p.set_mods(arg);
      } catch (e) {
        assert.ok(e instanceof W.FormatError, String(e));
        error = 'FormatError';
      }
      assert.equal(error, step.error, JSON.stringify(step.op).slice(0, 60));
      assert.equal(toHex(p.encode()), step.hex, JSON.stringify(step.op).slice(0, 60));
    }
    assert.deepEqual(views(p), run.final);
  });
}

test('preset_label is the pedal numbering', () => {
  assert.deepEqual([0, 1, 3, 4, 59, 239].map(W.preset_label), g.labels);
});

test('a field out of its range is an error, not a wrapped number', () => {
  const p = new W.Preset();
  const m = W.mod_default('lfo');
  m.steps = 300;
  assert.throws(() => p.set_mods([m, ...Array(3).fill(W.mod_default('off'))]), RangeError);
});
