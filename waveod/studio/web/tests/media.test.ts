// src/proto/wvlib.ts and irs.ts against wvlib.py and irs.py (tests/gen_golden_media.py, tests/media_fixtures.py).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import * as L from '../src/proto/wvlib.ts';
import * as irs from '../src/proto/irs.ts';

const hex = (s: string) => Uint8Array.from(Buffer.from(s, 'hex'));
const toHex = (b: Uint8Array) => Buffer.from(b).toString('hex');
const g = JSON.parse(readFileSync(new URL('./media_golden.json', import.meta.url), 'utf8'));
const plain = (x: unknown) => JSON.parse(JSON.stringify(x));
const mview = (m: L.Module) => ({ id: m.id, menu: m.menu, name: m.name, category: m.category, flags: m.flags, params: m.params, state: m.state, buffer: m.buffer, elf: toHex(m.elf) });
function attempt<T>(f: () => T) {
  try { return { result: plain(f()), error: null }; } catch (e) { assert.ok(e instanceof L.LibraryError, String(e)); return { result: null, error: 'LibraryError' }; }
}

for (const c of g.describe) {
  test(`wvlib describe: ${c.name}`, () => assert.deepEqual(attempt(() => mview(L.describe(hex(c.hex)))), { result: c.result, error: c.error }));
}

test('wvlib: the same adds and removes give the same library bytes', () => {
  const lib = new L.Library();
  for (const s of g.steps) {
    let error: string | null = null, result: unknown = null;
    try {
      if (s.op === 'add') result = mview(lib.add(hex(s.args[0]), s.args[1] ?? undefined, s.args[2] ?? undefined));
      else lib.remove(s.args[0]);
    } catch (e) {
      assert.ok(e instanceof L.LibraryError, String(e));
      error = 'LibraryError';
    }
    const at = `${s.op} ${JSON.stringify(s.args).slice(0, 30)}`;
    assert.equal(error, s.error, at);
    assert.deepEqual(plain(result), s.result, at);
    assert.deepEqual(lib.modules.map((m) => m.id), s.ids, at);
    assert.equal(toHex(lib.pack()), s.pack, at);
  }
});

for (const c of g.parse) {
  test(`wvlib parse: ${c.name}`, () => assert.deepEqual(attempt(() => L.Library.parse(hex(c.hex)).modules.map(mview)), { result: c.result, error: c.error }));
}

test('wvlib: an empty library packs as Python packs it, and parses back empty', () => {
  assert.equal(toHex(new L.Library().pack()), g.empty_lib);
  assert.equal(L.Library.parse(hex(g.empty_lib)).length, 0);
});

const reader = (img: Uint8Array) => (off: number, n: number) => img.slice(off, off + n);
const slotView = (s: irs.FsSlot | null) => (s === null ? null : { name: s.name, data: toHex(s.data) });

for (const c of g.user_fs) {
  test(`user IR file system: ${c.name}`, async () => {
    assert.deepEqual((await irs.user_slots(reader(hex(c.hex)))).map(slotView), c.result);
  });
}

for (const c of g.clone_fs) {
  test(`Clone file system: ${c.name}`, async () => {
    const got = await irs.clone_slots(reader(hex(c.hex)), c.wanted ?? undefined);
    assert.deepEqual(Object.fromEntries(Object.entries(got).map(([k, v]) => [k, slotView(v)])), c.result);
  });
}

test('irs pack / unpack: the slot bytes as Python makes them (halves to even, clipped)', () => {
  assert.equal(toHex(irs.pack(g.samples)), g.packed);
  assert.deepEqual(irs.unpack(hex(g.packed)), g.unpacked);
});
