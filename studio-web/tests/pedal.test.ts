// The TypeScript Pedal against what protocol.py does with the same pedal answers (tests/gen_golden_pedal.py).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Link, NotWaveod, PedalError } from '../src/proto/link.ts';
import * as P from '../src/proto/pedal.ts';
import { FLAG_DATA, FLAG_REQ, Reassembler, message, packets } from '../src/proto/sysex.ts';
import { createHash } from 'node:crypto';
import * as L from '../src/proto/wvlib.ts';
import { Link as CLink, Table, type Block } from '../src/proto/controls.ts';
import type { Transport } from '../src/transport/types.ts';

const hex = (s: string) => Uint8Array.from(Buffer.from(s, 'hex'));
const toHex = (b: Uint8Array) => Buffer.from(b).toString('hex');
const cases = JSON.parse(readFileSync(new URL('./pedal_golden.json', import.meta.url), 'utf8')) as {
  name: string; method: string; replies: [number, string][]; requests: [number, string, number][]; result: unknown; error: string | null;
  flash: { base: number; hex: string } | null; screen: boolean;
}[];

/** a pedal that answers each request with the next canned reply (the flash and the screen answer by themselves), and keeps what it was sent */
function fake(replies: [number, string][], c?: { flash: { base: number; hex: string } | null; screen: boolean }) {
  const requests: [number, string, number][] = [];
  const listeners = new Set<(p: Uint8Array) => void>();
  const rx = new Reassembler();
  const queue = [...replies];
  const flash = c?.flash ? { base: c.flash.base, img: hex(c.flash.hex) } : null;
  const t: Transport = {
    kind: 'websocket', label: 'fake',
    async send(p) {
      const r = rx.feed(p);
      if (r && 'cmd' in r && (r.flag === FLAG_REQ || r.flag === FLAG_DATA)) {
        requests.push([r.cmd, toHex(r.payload), r.flag]);
        const q = new DataView(r.payload.buffer, r.payload.byteOffset, r.payload.byteLength);
        let reply: [number, Uint8Array] | undefined;
        if (flash && r.cmd === P.FLASH) {
          const off = q.getUint32(0, true), n = q.getUint32(4, true);
          const body = new Uint8Array(n);
          body.set(flash.img.subarray(off - flash.base, off - flash.base + n));
          reply = [P.FLASH, Uint8Array.from([...new Uint8Array(new Uint32Array([off, n]).buffer), ...body])];
        } else if (c?.screen && r.cmd === P.SCREEN) {
          const y = q.getUint32(0, true), n = Math.min(q.getUint32(4, true), 272 - y);
          const rows = Array.from({ length: n }, (_, k) => Uint8Array.from({ length: 480 * 4 }, (_, i) => ((y + k) * 31 + i) & 255));
          reply = [P.SCREEN, Uint8Array.from([...new Uint8Array(new Uint32Array([y, n]).buffer), ...rows.flatMap((x) => Array.from(x))])];
        } else {
          const next = queue.shift();
          if (!next) return;                                  // no answer: the request times out, or none is expected
          reply = [next[0], hex(next[1])];
        }
        for (const q2 of packets(message(reply[0], reply[1]), FLAG_DATA)) setImmediate(() => listeners.forEach((l) => l(q2)));
      }
    },
    onPacket(l) { listeners.add(l); return () => listeners.delete(l); },
    onClose() { return () => {}; },
    async close() {},
  };
  return { t, requests };
}

const cmdOf = (n: number) => n >>> 0;
const name = (k: string) => k.replace(/^[a-z]/, (c) => c) as keyof P.Pedal;

const calls: Record<string, (p: P.Pedal) => Promise<unknown>> = {
  info: (p) => p.info(),
  presets: (p) => p.presets(),
  get: (p) => p.get(5),
  put: (p) => p.put(3, Uint8Array.from({ length: 40 }, (_, i) => i)),
  load: (p) => p.load(9),
  move: (p) => p.move(2, 7),
  copy: (p) => p.copy(1, 4),
  erase: (p) => p.erase(12),
  flash_status: (p) => p.flash_status(),
  meters: (p) => p.meters(),
  rig: (p) => p.rig(),
  block: (p) => p.block(4),
  catalog: (p) => p.catalog(2),
  settings: (p) => p.settings(),
  set_settings: (p) => p.set_settings({ input_level: 3, eq: { '2': -1.5 } }),
};
const linkView = (l: CLink) => ({ key: l.key, modes: l.modes, when: l.when, action: l.action, slot: l.slot, arg: l.arg, curve: l.curve, flags: l.flags, off: l.off, on: l.on });
const tview = (t: Table) => ({ links: t.links.map(linkView), colour: t.colour, label: t.label, keymode: t.keymode, scene_colour: t.scene_colour, hex: toHex(t.encode()) });
const globalTable = () => new Table([new CLink(0, 2, 0, 1, -1, 8), new CLink(2, 7, 0, 3, 1, 3, 0, 0, 0.25, 0.75), new CLink(12, 7, 0, 5, 2, 7, 1, 0, 0, 127)],
  [1, 2, 3, 4, 5, 6], ['A', 'Sólo', '', '', '', ''], [0x77, 0, 0, 0, 0, 0], [1, 0, 0, 0, 0, 7]);
const mview = (m: L.Module) => ({ id: m.id, menu: m.menu, name: m.name, category: m.category, flags: m.flags, params: m.params, state: m.state, buffer: m.buffer, elf: toHex(m.elf) });
const slotView = (x: { name: string; data: Uint8Array } | null) => (x ? { name: x.name, data: toHex(x.data) } : null);
const libImage = () => hex(cases.find((c) => c.name === 'library')!.flash!.hex);
const cdata = Uint8Array.from({ length: 200 }, (_, i) => i);
const ud = Uint8Array.from({ length: 4096 }, (_, i) => (i * 7) & 255);
const sha = (b: Uint8Array) => createHash('sha256').update(b).digest('hex');
const frecord = Uint8Array.from([0x57, 0x46, 1, 0, ...Array.from({ length: 30 }, (_, i) => i)]);
const special: Record<string, (p: P.Pedal) => Promise<unknown>> = {
  info: async (p) => { const { engine, ...r } = await p.info(); assert.equal(engine, 'qme200'); return r; },    // the Python has no `engine`
  clocks: (p) => p.clocks(),
  lock_test: (p) => p.lock_test(),
  latency_result: (p) => p.latency_result(),
  measure_latency: (p) => p.measure_latency(P.LAT_ROUTES.AUX),
  'measure_latency:not started': (p) => p.measure_latency(0),
  'measure_latency:progress': async (p) => { const out: number[][] = []; await p.measure_latency(3, (a, b) => out.push([a, b])); return out; },
  'measure_latency:cancelled': (() => { let n = 0; return (p: P.Pedal) => p.measure_latency(0, undefined, () => ++n >= 2); })(),
  library_info: (p) => p.library_info(),
  library: async (p) => (await p.library()).modules.map(mview),
  write_library: (p) => p.write_library(libImage().subarray(0, 9000)),
  'write_library:progress': async (p) => { const out: number[][] = []; await p.write_library(libImage().subarray(0, 5000), (a, b) => out.push([a, b])); return out; },
  'write_library:check failed': (p) => p.write_library(libImage().subarray(0, 3000)),
  clone_names: (p) => p.clone_names(),
  clones: (p) => p.clones(),
  write_clone: (p) => p.write_clone(4, 'Mi captura ñ de nombre largo', cdata),
  'write_clone:bad slot': (p) => p.write_clone(20, 'x', cdata),
  'write_clone:not ok': (p) => p.write_clone(4, 'x', cdata),
  'write_clone:other slot': (p) => p.write_clone(4, 'x', cdata),
  ir_names: (p) => p.ir_names(),
  write_ir: (p) => p.write_ir(3, 'Mi IR ñ with a long name', ud),
  'write_ir:bad slot': (p) => p.write_ir(20, 'x', ud),
  'write_ir:bad size': (p) => p.write_ir(3, 'x', ud.subarray(0, 100)),
  'write_ir:not ok': (p) => p.write_ir(3, 'x', ud),
  rename_ir: (p) => p.rename_ir(7, 'Ñew name that is long'),
  'rename_ir:bad slot': (p) => p.rename_ir(-1, 'x'),
  user_irs: async (p) => (await p.user_irs()).map(slotView),
  clone_data: async (p) => Object.fromEntries(Object.entries(await p.clone_data()).map(([k, v]) => [k, slotView(v)])),
  live: (p) => p.live(5, Uint8Array.from([0x57, 0x50, 1, 0, 0x61, 0x62, 0x63])),
  'live:refused': (p) => p.live(5, Uint8Array.from([0x57, 0x50])),
  controls: (p) => p.controls(['A', 'FS2'], [1, 0, -2, 0], [10, 20], [100, null, 5000]),
  'controls:defaults': (p) => p.controls(),
  'controls:touch up': (p) => p.controls(['MENU'], [0, 0, 0, 3], false, [-5, 0, 3.9]),
  screen: async (p) => { const a = await p.screen(); await p.screen(); return { size: a.length, sha: sha(a) }; },
  read_flash: (p) => p.read_flash(0x100, 0x40),
  'read_flash:wrong then right': (p) => p.read_flash(0x100, 4),
  dump: async (p) => { const out: number[][] = []; const d = await p.dump(0x80, 0x4100, (a, b) => out.push([a, b])); return { sha: sha(d), size: d.length, progress: out }; },
  'dump:cancelled': (() => { let n = 0; return (p: P.Pedal) => p.dump(0, 0x6000, undefined, () => ++n >= 2); })(),
  favorites: (p) => p.favorites(),
  favorite_get: (p) => p.favorite_get(3),
  'favorite_get:none': (p) => p.favorite_get(9),
  favorite_put: (p) => p.favorite_put(3, frecord),
  'favorite_put:new': (p) => p.favorite_put(P.FAV_NEW, frecord),
  'favorite_put:full': (p) => p.favorite_put(P.FAV_NEW, frecord),
  favorite_of: (p) => p.favorite_of(2, 'Mi Solo ñandú extra long name'),
  'favorite_of:refused': (p) => p.favorite_of(2, 'x'),
  favorite_apply: (p) => p.favorite_apply(3, 4),
  'favorite_apply:cell': (p) => p.favorite_apply(3, -1, 7),
  apply_record: (p) => p.apply_record(frecord, 2, -1),
  'apply_record:no model': (p) => p.apply_record(frecord),
  'apply_record:bad': (p) => p.apply_record(frecord),
  'apply_record:no room': (p) => p.apply_record(frecord),
  describe: async (p) => { const d = await p.describe(5); return { table: tview(d.table), blocks: d.blocks.map((b: Block) => ({ slot: b.slot, menu: b.menu, name: b.name, params: b.params.map((q) => ({ index: q.index, knob: q.knob, name: q.name, min: q.min, max: q.max, step: q.step })) })) }; },
  'describe:wrong index': (p) => p.describe(6),
  global_controls: async (p) => tview(await p.global_controls()),
  set_global_controls: (p) => p.set_global_controls(globalTable()),
  'edit:param': (p) => p.edit(0, 3, 2, 0, 7.5),
  'edit:name': (p) => p.edit(P.EDIT_OP.NAME, 0, 0, 0, 0, 'Solo ç'),
  'edit:refused': (p) => p.edit(P.EDIT_OP.PLACE, -1, 4, 2),
  'set_settings:refused': (p) => p.set_settings({ input_level: 9 }),
};

/** the Python result with bytes as {hex} turned into Uint8Array, for comparing */
function plain(x: unknown): unknown {
  if (x instanceof Uint8Array) return { hex: toHex(x) };
  if (Array.isArray(x)) return x.map(plain);
  if (x && typeof x === 'object') return Object.fromEntries(Object.entries(x).map(([k, v]) => [k, plain(v)]));
  return x;
}

/** the texts of the Python side are in Portuguese (status_text): they are the page's to translate, not compared */
function noText(x: unknown): unknown {
  if (Array.isArray(x)) return x.map(noText);
  if (x && typeof x === 'object') return Object.fromEntries(Object.entries(x).filter(([k]) => k !== 'status_text').map(([k, v]) => [k, noText(v)]));
  return x;
}

for (const c of cases) {
  test(`pedal ${c.name}`, async () => {
    const { t, requests } = fake(c.replies, c);
    const pedal = new P.Pedal(new Link(t, 1000));
    pedal.wait = async () => {};
    const call = special[c.name] ?? special[c.method] ?? calls[c.method];
    assert.ok(call, `no call for ${c.name}`);
    let result: unknown, error: string | null = null;
    try {
      result = await call(pedal);
    } catch (e) {
      assert.ok(e instanceof PedalError || e instanceof L.LibraryError, String(e));
      error = e instanceof NotWaveod ? 'NotWaveod' : e instanceof L.LibraryError ? 'LibraryError' : 'PedalError';
    }
    assert.equal(error, c.error);
    assert.deepEqual(requests.map(([a, b, f]) => [cmdOf(a), b, f]), c.requests.map(([a, b, f]) => [cmdOf(a), b, f]), 'the requests');
    if (!error && c.result !== null) {
      const got = plain(result === undefined ? null : result);
      assert.deepEqual(noText(JSON.parse(JSON.stringify(got))), noText(c.result));
    }
  });
}

test('a pedal that does not answer: NotWaveod after the retries, the request sent again', async () => {
  const { t, requests } = fake([]);
  const pedal = new P.Pedal(new Link(t, 60));
  await assert.rejects(pedal.info(), NotWaveod);
  assert.equal(requests.length, 2, 'info is asked twice');
});

test('requests go one at a time, in order', async () => {
  const { t, requests } = fake([[P.LOAD, ''], [P.LOAD, '']]);
  const pedal = new P.Pedal(new Link(t, 1000));
  await Promise.all([pedal.load(1), pedal.load(2)]);
  assert.deepEqual(requests.map((r) => r[1]), ['01000000', '02000000']);
});

void name;
