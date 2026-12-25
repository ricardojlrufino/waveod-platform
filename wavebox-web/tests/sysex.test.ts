import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { lzoDecompress, lzoStore } from '../src/proto/lzo.ts';
import { FLAG_DATA, FLAG_NAK, Reassembler, message, packets } from '../src/proto/sysex.ts';

const hex = (s: string) => Uint8Array.from(Buffer.from(s, 'hex'));
const golden = JSON.parse(readFileSync(new URL('./golden.json', import.meta.url), 'utf8'));

test('lzoStore is the Python encoder byte for byte, and decodes back', () => {
  for (const s of golden.stored) {
    const data = hex(s.data);
    assert.deepEqual(lzoStore(data), hex(s.z), `n=${s.n}`);
    assert.deepEqual(lzoDecompress(hex(s.z)), data, `n=${s.n}`);
  }
});

test('lzoDecompress decodes the streams with matches like the Python decoder', () => {
  assert.ok(golden.matches.length >= 40);
  for (const m of golden.matches) assert.deepEqual(lzoDecompress(hex(m.z)), hex(m.out), m.what);
});

test('lzoDecompress refuses a cut stream instead of reading past it', () => {
  assert.throws(() => lzoDecompress(Uint8Array.of(0x15, 1, 2)));
});

test('messages and packets are the Python ones byte for byte', () => {
  for (const p of golden.packs) {
    const msg = message(p.cmd, hex(p.payload));
    assert.deepEqual(msg, hex(p.message), `message ${p.cmd.toString(16)}`);
    const pk = packets(msg, FLAG_DATA);
    assert.equal(pk.length, p.packets.length);
    pk.forEach((x, i) => assert.deepEqual(x, hex(p.packets[i])));
  }
});

test('the reassembler gives back what packets() cut, also from the Python packets', () => {
  for (const p of golden.packs) {
    const rx = new Reassembler();
    let got = null;
    for (const x of p.packets) got = rx.feed(hex(x)) ?? got;
    assert.ok(got && 'cmd' in got);
    assert.equal(got.cmd, p.cmd >>> 0);
    assert.deepEqual(got.payload, hex(p.payload));
  }
});

test('a packet out of order is dropped, a NAK reports its offset', () => {
  const pk = packets(message(0x1f000004, new Uint8Array(500).fill(9)));
  assert.ok(pk.length > 2);
  const rx = new Reassembler();
  assert.equal(rx.feed(pk[0]), null);
  assert.equal(rx.feed(pk[2]), null);                   // the second is missing
  const nak = Uint8Array.from(pk[0]);
  nak[8] = FLAG_NAK;
  nak[11] = 0x12;
  assert.deepEqual(new Reassembler().feed(nak), { flag: FLAG_NAK, offset: 0x12 });
});

test('a message of 16 KB or more does not fit', () => {
  assert.throws(() => packets(new Uint8Array(1 << 14)), RangeError);
});
