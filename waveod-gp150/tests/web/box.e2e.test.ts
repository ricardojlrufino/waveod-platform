// The box's editor server (engine/gp150/box_msgs.c: link, LZO, WebSocket, the messages) as it is in the firmware, with the engine stubbed
// (tests/box/harness.c), played by this package's Pedal over a real WebSocket. The GP-150's sources are in GP150_DIR, else
// ../waveod-gp150 beside waveOD's tree: without them it fails. Skipped only where there is no C compiler.
import { test, before, after } from 'node:test';
import assert from 'node:assert/strict';
import { spawn, spawnSync, type ChildProcess } from 'node:child_process';
import { existsSync, mkdtempSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { openWebSocket } from '../src/transport/websocket.ts';
import { Link, PedalError } from '../src/proto/link.ts';
import { Pedal, EDIT_OP } from '../src/proto/pedal.ts';
import { MAIN, Preset, SLOT } from '../src/proto/wvpreset.ts';
import { VFX_ROOM } from '../src/proto/vfx.ts';
import type { Transport } from '../src/transport/types.ts';

const root = new URL('../../../', import.meta.url).pathname;
const gp150 = process.env.GP150_DIR || join(root, '..', 'waveod-gp150');
const src = (f: string) => join(/(^|\/)gp150\//.test(f) ? gp150 : root, 'src', f);
const sources = ['engine/gp150/box_msgs.c', 'editor/link.c', 'editor/lzo.c', 'net/ws.c', 'net/midi_ws.c', 'fw/preset_format.c',
  'fw/preset_default.c', 'fw/wv_preset.c', 'fw/crc32.c', 'fw/preset_controls.c'];
const can = spawnSync('cc', ['--version']).status === 0;

let server: ChildProcess | undefined;
const port = 20000 + Math.floor(Math.random() * 20000);
const url = `ws://127.0.0.1:${port}/`;
const connections: Transport[] = [];

async function connect(): Promise<Pedal> {
  const t = await openWebSocket(url);
  connections.push(t);
  return new Pedal(new Link(t, 3000));
}

before(async () => {
  if (!can) return;
  for (const f of sources) assert.ok(existsSync(src(f)), `missing ${src(f)}: set GP150_DIR to the GP-150's tree`);
  const bin = join(mkdtempSync(join(tmpdir(), 'box-')), 'harness');
  const cc = spawnSync('cc', ['-std=gnu11', '-w', '-DWAVEOD_HOST', `-I${join(gp150, 'src')}`, `-I${join(root, 'src')}`, `-I${join(root, 'config')}`, join(import.meta.dirname, 'box/harness.c'),
    ...sources.map(src), '-lm', '-o', bin], { encoding: 'utf8' });
  assert.equal(cc.status, 0, cc.stderr);
  server = spawn(bin, [String(port)], { stdio: ['ignore', 'pipe', 'inherit'] });
  await new Promise<void>((ok, bad) => { server!.stdout!.once('data', () => ok()); server!.once('exit', () => bad(new Error('the harness did not start'))); });
});

after(async () => {
  for (const t of connections) await t.close().catch(() => {});
  server?.kill('SIGTERM');
});

const opts = { skip: can ? false : 'no C compiler' };

test('box: info says it is the GP-150\'s engine, and the preset list is waveod\'s', opts, async () => {
  const p = await connect();
  const i = await p.info();
  assert.equal(i.engine, 'gp150');
  assert.equal(i.presets, 240);
  assert.equal(i.protocol, 24);
  const list = await p.presets();
  assert.equal(list.length, 240);
  assert.equal(list[0].active, true);
  assert.equal(list[5].name, 'Empty 6');
});

test('box: a preset put in a place comes back as it was, and load makes it the active one', opts, async () => {
  const p = await connect();
  const first = await p.get(7);
  assert.equal(first.origin, 2);
  await p.put(7, first.data);
  const again = await p.get(7);
  assert.equal(again.origin, 0);
  assert.deepEqual(again.data, first.data);
  await p.load(7);
  assert.equal((await p.info()).active, 7);
  assert.equal((await p.info()).modified, false);
});

test('box: a preset that does not decode is refused', opts, async () => {
  const p = await connect();
  await assert.rejects(p.put(3, Uint8Array.from([1, 2, 3, 4, 5, 6, 7, 8])), PedalError);
});

test('box: the VFX slots: empty at first, an effect written shows in its slot', opts, async () => {
  const p = await connect();
  const before_ = await p.vfx_slots();
  assert.equal(before_.target, 'gp150');
  assert.equal(before_.slots.length, 150);
  assert.ok(before_.slots.every((s) => s.state === 'empty' && s.room === VFX_ROOM));
  const container = Uint8Array.from({ length: VFX_ROOM }, (_, i) => (i * 31 + 7) & 255);    // a whole slot, which LZO does not shrink
  container.set([0x56, 0x46, 0x58, 0x35]);
  await p.vfx_write(12, container);
  const s = (await p.vfx_slots()).slots[11];
  assert.equal(s.slot, 12);
  assert.equal(s.state, 'whole');
  assert.equal(s.id, 0x35584656);
  assert.equal(s.name, 'Effect 12');
});

test('box: a refusal comes as the status the firmware gives, and a slot out of range never goes out', opts, async () => {
  const p = await connect();
  await assert.rejects(p.vfx_write(20, Uint8Array.from([0xEE, 1, 2, 3])), /wrong CRC/);
  await assert.rejects(p.vfx_write(151, Uint8Array.from([1, 2, 3, 4])), /no slot 151/);
  await assert.rejects(p.vfx_write(1, new Uint8Array(VFX_ROOM + 1)), /do not fit/);
});

test('box: an effect of a list, with its knobs', opts, async () => {
  const p = await connect();
  const a = await p.vfx_about(2, 4);
  assert.equal(a.block, 2);
  assert.equal(a.index, 4);
  assert.equal(a.installed, true);
  assert.equal(a.whole, true);
  assert.equal(a.effect?.id, 0x44332211);
  assert.equal(a.effect?.name, 'Fuzz');
  assert.equal(a.effect?.type, 'DST');
  assert.equal(a.effect?.cost, 12);
  assert.deepEqual(a.effect?.knobs.map((k) => [k.name, k.min, k.max, k.step, k.default, k.hidden]),
    [['Gain', 0, 100, 1, 50, false], ['Level', -12, 12, 0.5, 0, true]]);
});

test('box: the reload is asked for and answered; the lists are read again', opts, async () => {
  const p = await connect();
  const before_ = (await p.vfx_about(2, 0)).count;
  await p.vfx_reload();
  await new Promise((r) => setTimeout(r, 50));
  assert.equal((await p.vfx_about(2, 0)).count, before_ + 1);
});

test('box: a page that reconnects takes the place of the old one', opts, async () => {
  const old = await connect();
  assert.equal((await old.info()).engine, 'gp150');
  const fresh = await connect();
  assert.equal((await fresh.info()).engine, 'gp150');
  await assert.rejects(old.info());
});

/** a preset with this name in place i */
async function named(p: Pedal, i: number, name: string) {
  const r = Preset.decode((await p.get(0)).data);
  r.name = name;
  await p.put(i, r.encode());
}

async function names(p: Pedal, from: number, to: number) {
  return (await p.presets()).slice(from, to + 1).map((x) => (x.origin === 2 ? '-' : x.name));
}

test('box: copy puts a preset over another', opts, async () => {
  const p = await connect();
  await named(p, 20, 'Alpha');
  await p.copy(20, 21);
  assert.deepEqual(await names(p, 20, 21), ['Alpha', 'Alpha']);
  await assert.rejects(p.copy(20, 240), PedalError);
  await assert.rejects(p.copy(-1 >>> 0, 3), PedalError);
});

test('box: move shifts the places between, in both directions', opts, async () => {
  const p = await connect();
  for (const [i, n] of [[30, 'A'], [31, 'B'], [32, 'C'], [33, 'D']] as const) await named(p, i, n);
  await p.move(30, 32);
  assert.deepEqual(await names(p, 30, 33), ['B', 'C', 'A', 'D']);
  await p.move(32, 30);
  assert.deepEqual(await names(p, 30, 33), ['A', 'B', 'C', 'D']);
  await p.move(33, 31);
  assert.deepEqual(await names(p, 30, 33), ['A', 'D', 'B', 'C']);
  await p.move(31, 31);
  assert.deepEqual(await names(p, 30, 33), ['A', 'D', 'B', 'C']);
  await assert.rejects(p.move(0, 240), PedalError);
});

test('box: an empty place stays empty when it moves, and a preset moves into it', opts, async () => {
  const p = await connect();
  await named(p, 40, 'X');
  await p.move(41, 40);                               // 41 is empty: it goes to 40, and X to 41
  assert.deepEqual(await names(p, 40, 41), ['-', 'X']);
});

test('box: the active preset keeps being the same one when it moves', opts, async () => {
  const p = await connect();
  for (const [i, n] of [[50, 'a'], [51, 'b'], [52, 'c']] as const) await named(p, i, n);
  await p.load(50);
  await p.move(50, 52);
  assert.equal((await p.info()).active, 52);
  await p.move(51, 50);                               // b is in front of the active one now: it does not move
  assert.equal((await p.info()).active, 52);
  await p.move(52, 50);
  assert.equal((await p.info()).active, 50);
});

test('box: a preset moved over the active one makes it shift by one place', opts, async () => {
  const p = await connect();
  for (const [i, n] of [[70, 'a'], [71, 'b'], [72, 'c']] as const) await named(p, i, n);
  await p.load(71);
  await p.move(70, 72);                               // a goes behind b: b is at 70 now
  assert.equal((await p.info()).active, 70);
  assert.equal((await names(p, 70, 70))[0], 'b');
  await p.move(72, 70);                               // a comes back in front of it
  assert.equal((await p.info()).active, 71);
  assert.equal((await names(p, 71, 71))[0], 'b');
});

test('box: erase empties a place', opts, async () => {
  const p = await connect();
  await named(p, 60, 'Gone');
  assert.deepEqual(await names(p, 60, 60), ['Gone']);
  await p.erase(60);
  assert.deepEqual(await names(p, 60, 60), ['-']);
  await assert.rejects(p.erase(240), PedalError);
});

test('box: describe gives the control table, and the blocks of the preset in play with their parameters', opts, async () => {
  const p = await connect();
  await p.load(0);
  const d = await p.describe(0);
  assert.ok(d.table);
  assert.deepEqual(d.blocks.map((b) => [b.slot, b.menu, b.name]), [[7, 9, 'Echo'], [2, 2, 'Fuzz']]);
  assert.deepEqual(d.blocks[1].params.map((x) => [x.knob, x.name, x.min, x.max, x.step]), [[1, 'Gain', 0, 100, 1], [3, 'Level', -12, 12, 0.5]]);
  assert.deepEqual(d.blocks[0].params.map((x) => [x.knob, x.name, x.max]), [[0, 'Time', 1000]]);
  const edited = await p.describe(0xFFFF);
  assert.equal(edited.blocks.length, 2);
});

test('box: describe of a preset that does not play has its table, and its blocks looked at in the library, not loaded', opts, async () => {
  const p = await connect();
  await p.load(0);
  const d = await p.describe(9);
  assert.ok(d.table);
  assert.equal(d.blocks.length, 0);                      // nothing stored there with an effect
  const r = Preset.decode((await p.get(9)).data);
  r.name = 'Stored';
  const main = Uint8Array.from(r.chunk(MAIN)!);
  main[6] = 2; main[7] = 2; main[8] = 7;                       // the chain: blocks 2 and 7
  r.set_chunk(MAIN, main);
  for (const [slot, menu] of [[2, 2], [7, 9]]) {
    const b = new Uint8Array(10);
    new DataView(b.buffer).setInt8(2, menu);
    b[0] = slot; b[1] = 1;
    r.chunks.push([SLOT, b]);
  }
  await p.put(31, r.encode());
  const s = await p.describe(31);
  assert.deepEqual(s.blocks.map((b) => [b.slot, b.menu, b.name]).sort(), [[2, 2, 'Fuzz'], [7, 9, 'Echo']]);
  assert.deepEqual(s.blocks.find((b) => b.slot === 2)!.params.map((x) => [x.knob, x.name, x.max]), [[1, 'Gain', 100], [3, 'Level', 12]]);
  await assert.rejects(p.describe(240), PedalError);
});

test('box: rig names the blocks of the chain with their cells, and block lists the knobs', opts, async () => {
  const p = await connect();
  const r = await p.rig() as any;
  assert.deepEqual(r.blocks.map((b: any) => [b.slot, b.menu, b.cell, b.name]), [[2, 2, 1, 'Fuzz'], [7, 9, 0, 'Echo']]);
  assert.deepEqual(r.order, [7, 2]);
  const params = await p.block(2);
  assert.deepEqual(params.map((q: any) => q.name), ['Gain', 'Level']);
  await assert.rejects(p.block(5), PedalError);
});

test('box: catalog lists the models of a menu', opts, async () => {
  const p = await connect();
  assert.deepEqual((await p.catalog(2)).map((i) => i.name), ['Fuzz', 'Dirt']);
  assert.deepEqual((await p.catalog(4)).map((i) => i.name), ['Amp']);
  const fuzz = (await p.catalog(2))[0];
  assert.equal(fuzz.cost, 12);
  assert.deepEqual(fuzz.params?.map((q) => [q.name, q.knob, q.sync, q.min, q.max]), [['Gain', 0, 0, 0, 100], ['Level', 1, 0x10, -12, 12]]);
  assert.deepEqual(await p.catalog(40), []);
});

test('box: edit changes a knob, on / off, the model, and gen moves', opts, async () => {
  const p = await connect();
  const g0 = (await p.rig() as any).gen;
  assert.equal((await p.edit(EDIT_OP.PARAM, 2, 0, 0, 77)).result, 0);
  assert.equal((await p.block(2))[0].value, 77);
  const on = await p.edit(EDIT_OP.ON, 2, 1);
  assert.ok(on.gen > g0);
  assert.equal(((await p.rig() as any).blocks[0].on), true);
  const cat = await p.catalog(2);
  assert.equal((await p.edit(EDIT_OP.REPLACE, 2, 2, cat[1].index)).result, 0);
  assert.equal(((await p.rig() as any).blocks.find((b: any) => b.slot === 2).name), 'Dirt');
  assert.equal((await p.edit(EDIT_OP.PARAM, 2, 9, 0, 1)).result, -21);
});

test('box: edit places, moves and removes a block', opts, async () => {
  const p = await connect();
  const cat = await p.catalog(4);
  const placed = await p.edit(EDIT_OP.PLACE, 5, 4, cat[0].index);
  assert.ok(placed.result >= 0);
  let r = await p.rig() as any;
  assert.equal(r.blocks.find((b: any) => b.slot === placed.result).cell, 5);
  assert.equal((await p.edit(EDIT_OP.PLACE, 5, 4, cat[0].index)).result, -21);       // the cell is taken
  await p.edit(EDIT_OP.MOVE, placed.result, 0);                                       // swaps with Echo
  r = await p.rig();
  assert.equal(r.blocks.find((b: any) => b.slot === placed.result).cell, 0);
  assert.equal(r.blocks.find((b: any) => b.slot === 7).cell, 5);
  await p.edit(EDIT_OP.INSERT, 7, 1, 0);                                              // Echo to the head of lane 2
  r = await p.rig();
  assert.equal(r.blocks.find((b: any) => b.slot === 7).cell, 6);
  await p.edit(EDIT_OP.REMOVE, placed.result);
  r = await p.rig();
  assert.ok(!r.blocks.some((b: any) => b.slot === placed.result));
});

test('box: edit sets the routing, and saves with a name', opts, async () => {
  const p = await connect();
  assert.equal((await p.edit(EDIT_OP.ROUTE, 1, 2, 4)).result, 1);
  assert.deepEqual(((await p.rig() as any).route.mode), 1);
  assert.equal((await p.edit(EDIT_OP.JOINT, 1, 60)).result, 0);
  assert.equal(((await p.rig() as any).route.joints[1]), 60);
  await p.edit(EDIT_OP.NAME, 0, 0, 0, 0, 'My tone');
  assert.equal((await p.edit(EDIT_OP.SAVE, 9)).result, 0);
  const r = await p.rig() as any;
  assert.equal(r.name, 'My tone');
  assert.equal(r.index, 9);
  assert.equal(r.dirty, false);
});
