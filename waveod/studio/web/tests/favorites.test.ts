// src/proto/favorites.ts against studio/waveod_studio/favorites.py (tests/gen_golden_favorites.py).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import * as F from '../src/proto/favorites.ts';

const hex = (s: string) => Uint8Array.from(Buffer.from(s, 'hex'));
const toHex = (b: Uint8Array) => Buffer.from(b).toString('hex');
const g = JSON.parse(readFileSync(new URL('./favorites_golden.json', import.meta.url), 'utf8'));
const plain = (x: unknown) => JSON.parse(JSON.stringify(x));

for (const c of g.encoded) {
  test(`favorite encode: ${c.name}`, () => {
    if (c.error) return assert.throws(() => F.encode(c.favorite), F.FavoriteError);
    assert.equal(toHex(F.encode(c.favorite)), c.hex);
  });
}

for (const c of g.decoded) {
  test(`favorite decode: ${c.name}`, () => {
    if (c.error) return assert.throws(() => F.decode(hex(c.hex)), F.FavoriteError);
    assert.deepEqual(plain(F.decode(hex(c.hex))), c.favorite);
  });
}

for (const c of g.read) {
  test(`favorites file: ${c.name}`, () => {
    if (c.error) return assert.throws(() => F.read_file(hex(c.hex)), F.FavoriteError);
    assert.deepEqual(plain(F.read_file(hex(c.hex))), c.result);
  });
}

test('a favorites file written here is read back, and by Python', () => {
  const bytes = F.file_bytes(g.back);
  assert.deepEqual(JSON.parse(new TextDecoder().decode(bytes)), g.file_back);
  assert.deepEqual(plain(F.read_file(bytes)), g.back);
});

test('a record decoded and encoded again is the same record', () => {
  for (const c of g.encoded.filter((e: { hex: string | null }) => e.hex)) {
    assert.equal(toHex(F.encode(F.decode(hex(c.hex)))), toHex(F.encode(c.favorite)), c.name);
  }
});
