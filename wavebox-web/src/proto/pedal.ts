// The waveod firmware's own group 0xF (src/editor/wv_msgs.c and the wv_*_msgs.c files): port of studio/waveod_studio/protocol.py.
// Answers keep the Python names (snake_case) so the same golden vectors check both. Texts here are English; the page translates.
import { Builder, Reader, cstring } from './reader.ts';
import { Cancelled, Link, PedalError, NotWaveod, hex } from './link.ts';
import type { RequestOptions } from './link.ts';
import { Table, parse_describe } from './controls.ts';
import { Library } from './wvlib.ts';
import * as irs from './irs.ts';
import { toLatin1 } from './pack.ts';
import { FLAG_DATA } from './sysex.ts';
import { VFX_ROOM, VFX_SLOTS, VFX_STATUS, parseAbout, parseSlots } from './vfx.ts';

export const FLASH = 0x1f000000, INFO = 0x1f000001, LIST = 0x1f000002, GET = 0x1f000003, PUT = 0x1f000004,
  LOAD = 0x1f000005, MOVE = 0x1f000006, COPY = 0x1f000007, DESCRIBE = 0x1f000008, GLOBAL = 0x1f000009,
  GLOBAL_PUT = 0x1f00000a, RIG = 0x1f000015, BLOCK = 0x1f000016, CATALOG = 0x1f000017, EDIT = 0x1f000018,
  SETTINGS = 0x1f000019, SETTINGS_PUT = 0x1f00001a, FLASH_STATUS = 0x1f00001e, METERS = 0x1f000028,
  ERASE = 0x1f000029, LIVE = 0x1f00002a, FAVORITES = 0x1f000022, FAV_GET = 0x1f000023, FAV_PUT = 0x1f000024, FAV_OF = 0x1f000025,
  FAV_APPLY = 0x1f000026;
export const FAV_NEW = 0xffffffff, FAV_INLINE = 0xffffffff;
export const LATENCY = 0x1f00000b, LATENCY_GET = 0x1f00000c, LIB_INFO = 0x1f00000d, LIB_WRITE = 0x1f00000e, LIB_COMMIT = 0x1f00000f,
  CLONES = 0x1f000010, LOCK_TEST = 0x1f00001f, CONTROLS = 0x1f000020, SCREEN = 0x1f000021, CLOCKS = 0x1f000027;
/** the original's group 8 (Clone slots) and group 4 (user IRs) */
export const CLONE_NAMES = 0x18000000, CLONE_DATA = 0x18000001, CLONE_ACK = 0x18000003;
export const IR_NAMES = 0x14000000, IR_DATA = 0x14000001, IR_RENAME = 0x14000002, IR_ACK = 0x14000003;
export const ORIGINAL_CLONE_SLOTS = 10, CLONE_SLOTS = 20;
export const CLONE_EMPTY = 0, CLONE_ORIGINAL = 1, CLONE_NAM = 2, CLONE_NAM_48K = 3, CLONE_NAM_BROKEN = 4;
export const LIB_SECTOR = 0x1000, CHUNK = 0x2000, FLASH_SIZE = 0x800000;
export const LAT_ROUTES = { L: 0, R: 1, SEND: 2, PRESET: 3, AUX: 4 } as const;
export const LAT_BUSY = 1;
const LAT_STATUS: Record<number, string> = { 0: 'no test yet', 1: 'running', 2: 'done', 3: 'unstable', 4: 'no signal', 5: 'clipped', 6: 'cancelled' };
export const BUTTONS = ['MENU', 'EXIT', 'EFX', 'SAVE', 'DRUM', 'GLOBAL', 'CTRL', 'EXP', 'A', 'B', 'C', 'D', 'UP', 'DOWN', 'FS1', 'FS2'] as const;
export const SCREEN_W = 480, SCREEN_H = 272;

const sleep = (ms: number) => new Promise<void>((r) => setTimeout(r, ms));
const sum32 = (b: Uint8Array) => { let s = 0; for (const x of b) s += x; return s >>> 0; };

/** the EDIT request's operations (wv_rig_msgs.c) */
export const EDIT_OPS = ['PARAM', 'ON', 'PLACE', 'MOVE', 'REMOVE', 'REPLACE', 'ROUTE', 'JOINT', 'SCENE', 'VOLUME', 'BPM', 'SAVE',
  'SCENE_PICK', 'SCENE_COPY', 'SCENE_REVERT', 'SCENE_NAME', 'SCENE_PARAM', 'NAME', 'INSERT', 'ROW_IN', 'ROW_OUT', 'ROW3', 'MODE',
  'SCENE_FILL'] as const;
export const EDIT_OP = Object.fromEntries(EDIT_OPS.map((n, i) => [n, i])) as Record<(typeof EDIT_OPS)[number], number>;

export const EDITED = 0xffff;
const ITEM_KINDS = ['library', 'builtin', 'module', 'missing', 'missing', 'imported'];
const P_SYNCED = 1, P_SCENE = 2;

export const SETTING_IDS: Record<string, number> = {
  input_mode: 1, input_level: 2, aux: 3, cabs: 4, usb_mode: 5, usb_rec: 6, usb_mon: 7, usb_wet: 8, usb_aux: 9,
  midi_source: 10, midi_trs: 11, midi_usb: 12, clock_source: 13, clock_out: 14, eq_on: 15, tempo: 16, exp2_jack: 17,
  ext1: 18, ext2: 19, exp1_min: 20, exp1_max: 21, exp2_min: 22, exp2_max: 23, bank_select: 24, standby: 25, auto_cab: 26,
  a4: 32, tuner_mute: 33, tuner_strobe: 34, brightness: 35, cursor: 36, cab_original: 37, spill: 38, scene_manual: 39, language: 40,
  cpu_clock: 41, scene_view: 42, tuner_mono: 43, cpu_temp: 48, cpu_temp_max: 49, cpu_temp_min: 50,
};
const SETTING_NAMES = new Map(Object.entries(SETTING_IDS).map(([k, v]) => [v, k]));
const SETTING_EQ = 64;
const SETTING_FLOATS = new Set([48, 49, 50]);

const ERRORS: Record<number, string> = {
  [-10]: 'a place that does not exist', [-11]: 'the flash refused it', [-12]: 'not a preset', [-21]: 'bad arguments',
  [-22]: 'no room left', [-23]: 'the flash refused it',
};
const SETTING_ERRORS: Record<number, string> = { [-10]: 'no such setting', [-11]: 'only the pedal changes it', [-12]: 'out of range' };

export const errorText = (err: number) => ERRORS[err] ?? `error ${err}`;

const round1 = (x: number) => Math.round(x * 10) / 10;

export interface Setting { value: number | null; min: number; max: number; step: number; ro: boolean }
export type Settings = Record<string, Setting | (Setting | null)[]>;

function settingsOf(r: Uint8Array): Settings {
  const out: Settings = {};
  const eq: (Setting | null)[] = new Array(31).fill(null);
  const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
  for (let k = 0; k < r[0]; k++) {
    const sid = v.getUint8(4 + 20 * k), flags = v.getUint8(5 + 20 * k);
    let value: number | null = v.getFloat32(8 + 20 * k, true);
    const d: Setting = { value, min: v.getFloat32(12 + 20 * k, true), max: v.getFloat32(16 + 20 * k, true),
                step: v.getFloat32(20 + 20 * k, true), ro: !!(flags & 1) };
    if (SETTING_FLOATS.has(sid)) value = Number.isNaN(value) ? null : round1(value);
    else if (sid < SETTING_EQ) value = Math.round(value);
    d.value = value;
    if (sid >= SETTING_EQ) {
      if (sid - SETTING_EQ < eq.length) eq[sid - SETTING_EQ] = d;
    } else {
      const name = SETTING_NAMES.get(sid);
      if (name) out[name] = d;
    }
  }
  out.eq = eq;
  return out;
}

export interface Param {
  k: number; knob: number; synced: boolean; scene: boolean; min: number; max: number; step: number; default: number;
  value: number; name: string; text: string; options: string[];
}

function paramOf(r: Reader, k: number): Param {
  const knob = r.u8(), flags = r.u8();
  const p = { k, knob, synced: !!(flags & P_SYNCED), scene: !!(flags & P_SCENE), min: r.f32(), max: r.f32(), step: r.f32(),
              default: r.f32(), value: r.f32(), name: r.text(), text: r.text() };
  const options: string[] = [];
  for (let n = r.u8(); n > 0; n--) options.push(r.text());
  return { ...p, options };
}

function lanesOf(r: Reader) {
  const out: Record<string, unknown> = { rows: r.u8(), holds: !!r.u8() };
  const row = [];
  for (let i = 0; i < 3; i++) {
    const e: Record<string, unknown> = {
      in: { kind: r.u8(), row: r.u8(), col: r.u8(), level: r.u8() },
      out: { kind: r.u8(), row: r.u8(), col: r.u8(), level: r.u8(), pan: r.u8() },
    };
    Object.assign(e, { src: r.u8(), srow: r.u8(), scol: r.u8(), dst: r.u8(), drow: r.u8(), dcol: r.u8() });
    const flags = r.u8();
    e.live = { in: !!(flags & 1), out: !!(flags & 2), pan: !!(flags & 4) };
    row.push(e);
  }
  out.row = row;
  out.joint3 = Array.from({ length: 6 }, () => r.u8());
  out.cells = Array.from({ length: 18 }, () => r.i8());
  return out;
}

const VFX_INFO = 0x1F000030, VFX_ABOUT = 0x1F000031, VFX_WRITE = 0x1F000032, VFX_RELOAD = 0x1F000033;
const VFX_IMPORT = 0x1F00002B, TONE3000 = 0x1F00002C, MARKET = 0x1F00002D, HOST = 0x1F000060;
export const T3K_OP = { STATE: 0, BEGIN: 1, FETCH: 2, CANCEL: 3 };

export class Pedal {
  readonly link: Link;
  /** time passing on the pedal (measure_latency): a test or an emulator may make it faster */
  wait: (ms: number) => Promise<void> = sleep;
  constructor(link: Link) { this.link = link; }

  private request(cmd: number, payload?: Uint8Array, opts?: RequestOptions) { return this.link.request(cmd, payload, opts); }

  // ------------------------------------------------------------------ queries
  async info() {
    // the first request of a connection: the pedal may still be sending what it queued, so it gets a second try
    const r = await this.request(INFO, undefined, { retries: 1 });
    if (r.length < 52 || String.fromCharCode(...r.subarray(0, 4)) !== 'WVOD') throw new NotWaveod('the pedal does not run waveod');
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    return {
      protocol: v.getUint16(4, true), presets: v.getUint16(6, true), active: v.getUint16(8, true), modified: !!v.getUint8(10),
      store: { sectors: v.getUint32(12, true), used: v.getUint32(16, true), free: v.getUint32(20, true), live: v.getUint32(24, true) },
      version: cstring(r.subarray(28, 52)),
      engine: r[11] === 1 ? 'gp150' as const : 'qme200' as const,     // what plays: the GP-150's (the box) has the VFX messages below
    };
  }

  // ------------------------------------------------------------------ VFX effects (the GP-150's engine)
  /** the slots of installed effects */
  async vfx_slots() { return parseSlots(await this.request(VFX_INFO)); }

  /** an effect of a block's list (block 0..8 as the specification numbers them, 9 the CAB, 10 the VOL on the box) */
  async vfx_about(block: number, index: number) { return parseAbout(await this.request(VFX_ABOUT, new Builder().u32(block).u32(index).done())); }

  /** a container (or one part of a larger one) into a slot, 1..150. It shows in the lists after vfx_reload; an effect written again with
      another content is the newer version of the one listed */
  async vfx_write(slot: number, container: Uint8Array) {
    if (!(slot >= 1 && slot <= VFX_SLOTS)) throw new PedalError(`there is no slot ${slot}`);
    if (container.length > VFX_ROOM) throw new PedalError(`${container.length} bytes do not fit a slot (${VFX_ROOM}): a larger effect goes in parts`);
    const r = await this.request(VFX_WRITE, new Builder().u32(slot).bytes(container).done(), { timeoutMs: 10000 });
    const status = new DataView(r.buffer, r.byteOffset, r.byteLength).getInt32(4, true);
    if (status !== 0) throw new PedalError(`slot ${slot}: ${VFX_STATUS[status] ?? `error ${status}`}`);
  }

  /** waveod-desktop: a .vfx file into its effects' imported/ folder; the program reads it again by itself */
  async vfx_import(file: Uint8Array) {
    const PART = 8192;
    for (let at = 0; at < file.length; at += PART) {
      const part = file.subarray(at, at + PART);
      const r = await this.request(VFX_IMPORT, new Builder().u32(file.length).u32(at).u32(part.length).bytes(part).done(), { timeoutMs: 10000 });
      if (new DataView(r.buffer, r.byteOffset, r.byteLength).getInt32(4, true) !== 0) throw new PedalError(cstring(r.subarray(8)));
    }
  }

  /** waveod-desktop's TONE3000 (T3K_OP): the state is a line of JSON, '' while there is none */
  async t3k(op: number, arg = 0): Promise<string> {
    const parts: Uint8Array[] = [];
    for (let at = 0;;) {
      const r = await this.request(TONE3000, new Builder().u32(op).u32(arg).u32(at).done(), { timeoutMs: 10000 });
      const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
      const part = r.subarray(16);
      if (v.getInt32(4, true) !== 0) throw new PedalError(new TextDecoder().decode(part));
      parts.push(part.slice());
      at += part.length;
      if (!part.length || at >= v.getUint32(8, true)) break;
    }
    const all = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
    parts.reduce((at, p) => (all.set(p, at), at + p.length), 0);
    return new TextDecoder().decode(all);
  }

  /** waveod-desktop's marketplace: a command, answered later by the state that carries its number */
  async market_command(command: string, seq: number) {
    const text = new TextEncoder().encode(command);
    const r = await this.request(MARKET, new Builder().u32(1).u32(seq).u32(0).u32(text.length).bytes(text).done(), { timeoutMs: 10000 });
    if (new DataView(r.buffer, r.byteOffset, r.byteLength).getInt32(4, true) !== 0) throw new PedalError(new TextDecoder().decode(r.subarray(16)));
  }
  async market_state(): Promise<string> {
    const parts: Uint8Array[] = [];
    for (let at = 0;;) {
      const r = await this.request(MARKET, new Builder().u32(0).u32(0).u32(at).u32(0).done(), { timeoutMs: 10000 });
      const part = r.subarray(16);
      parts.push(part.slice());
      at += part.length;
      if (!part.length || at >= new DataView(r.buffer, r.byteOffset, r.byteLength).getUint32(8, true)) break;
    }
    const all = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
    parts.reduce((at, p) => (all.set(p, at), at + p.length), 0);
    return new TextDecoder().decode(all);
  }

  /** waveod-desktop itself (platform/desktop/host.c): a command and its answer, a line of JSON or ''. One at a time */
  host(command: string): Promise<string> {
    const turn = this.hostTurn.then(() => this.hostRun(command));
    this.hostTurn = turn.catch(() => undefined);
    return turn;
  }
  private hostTurn: Promise<unknown> = Promise.resolve();
  private async hostRun(command: string): Promise<string> {
    const text = new TextEncoder().encode(command);
    const parts: Uint8Array[] = [];
    for (let at = 0;;) {
      const ask = at ? new Builder().u32(0).u32(at).u32(0) : new Builder().u32(1).u32(0).u32(text.length).bytes(text);
      const r = await this.request(HOST, ask.done(), { timeoutMs: 15000 });
      const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
      const part = r.subarray(16);
      if (v.getInt32(4, true) !== 0) throw new PedalError(new TextDecoder().decode(part));
      parts.push(part.slice());
      at += part.length;
      if (!part.length || at >= v.getUint32(8, true)) break;
    }
    const all = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
    parts.reduce((at, p) => (all.set(p, at), at + p.length), 0);
    return new TextDecoder().decode(all);
  }

  /** list the effects again: the box does it in place (the sound goes on); a pedal restarts */
  async vfx_reload() { await this.request(VFX_RELOAD, undefined, { timeoutMs: 10000 }); }

  async flash_status() {
    const r = await this.request(FLASH_STATUS, undefined, { retries: 1 });
    if (r.length < 12) throw new PedalError('the flash status answer is too short');
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    const regs = (at: number) => [0, 1, 2].map((i) => { const x = v.getInt16(at + 2 * i, true); return x < 0 ? null : x; });
    const sr = regs(4);
    const head = r[11] || 12;
    const now = head >= 18 ? regs(12) : sr;
    return { jedec: v.getUint32(0, true) || null, sr, sr_now: now, lock: r[10], diag: cstring(r.subarray(head)) };
  }

  async meters(timeoutMs = 500) {
    const r = await this.request(METERS, undefined, { timeoutMs });
    if (r.length < 24) throw new PedalError('the meters answer is too short');
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    const [i, o, w, per, temp, mhz] = [0, 4, 8, 12, 16, 20].map((a) => v.getFloat32(a, true));
    let pools: { used: number; size: number }[] | null = null;
    let mods: { mod: number; slot: number; knob: number; value: number; off: number; on: number }[] | null = null;
    if (r.length >= 24 + 4 * 8) {
      pools = Array.from({ length: 4 }, (_, k) => ({ used: v.getUint32(24 + 8 * k, true), size: v.getUint32(28 + 8 * k, true) }));
    }
    let at = 24 + 4 * 8;
    if (r.length > at) {
      const n = r[at++];
      mods = [];
      for (let k = 0; k < n; k++) {
        if (at + 15 > r.length) break;
        mods.push({ mod: r[at], slot: r[at + 1], knob: r[at + 2], value: v.getFloat32(at + 3, true),
                    off: v.getFloat32(at + 7, true), on: v.getFloat32(at + 11, true) });
        at += 15;
      }
    }
    return { in_peak: i, out_peak: o, worst_ms: w, period_ms: per, temp_c: Number.isNaN(temp) ? null : round1(temp),
             core_mhz: Math.round(mhz), pools, mods };
  }

  async presets() {
    const r = await this.request(LIST);
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    const count = v.getUint16(0, true), active = v.getUint16(2, true);
    const out = [];
    for (let i = 0; i < count; i++) {
      const e = r.subarray(4 + 19 * i, 4 + 19 * (i + 1));
      out.push({ index: i, origin: e[0], place: e[1], name: cstring(e.subarray(2)), active: i === active });
    }
    return out;
  }

  /** {origin, data}: preset `index` in waveod's format (EDITED: the edited one, unsaved edits included) */
  async get(index: number) {
    const r = await this.request(GET, new Builder().u32(index).done());
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    const idx = v.getUint32(0, true), origin = v.getInt32(4, true), n = v.getUint32(8, true);
    if (idx !== index || origin < 0) throw new PedalError(`could not read preset ${index}`);
    return { origin, data: r.slice(12, 12 + n) };
  }

  /** {table, blocks} of preset `index` (EDITED: the edited one): its control table as the pedal plays it (converted from the
      original's fields when it has none) and the names and ranges of its blocks' parameters; needs protocol 2 */
  async describe(index: number) {
    const d = parse_describe(await this.request(DESCRIBE, new Builder().u32(index).done()));
    if (d.index !== index || d.origin < 0 || !d.table) throw new PedalError(`could not describe preset ${index}`);
    return { table: d.table, blocks: d.blocks };
  }

  /** the global control table; needs protocol 3 */
  async global_controls(): Promise<Table> {
    const t = Table.from_chunk(await this.request(GLOBAL));
    if (!t) throw new PedalError('the pedal gave no global control table');
    return t;
  }

  // ------------------------------------------------------------------ changes
  /** store the global control table (the links that may not be global are left out by the pedal); it plays at once */
  async set_global_controls(table: Table) {
    const body = table.chunk();
    const r = await this.request(GLOBAL_PUT, new Builder().u32(body.length).bytes(body).done(), { timeoutMs: 8000 });
    const err = new DataView(r.buffer, r.byteOffset, r.byteLength).getInt32(0, true);
    if (err) throw new PedalError(`the global controls were not written: ${errorText(err)}`);
  }

  async put(index: number, data: Uint8Array) {
    const r = await this.request(PUT, new Builder().u32(index).u32(data.length).bytes(data).done(), { timeoutMs: 8000 });
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    const err = v.getInt32(4, true);
    if (err) throw new PedalError(`preset ${index} was not written: ${errorText(err)}`);
  }

  async load(index: number) { await this.request(LOAD, new Builder().u32(index).done()); }
  move(src: number, dst: number) { return this.pair(MOVE, src, dst); }
  copy(src: number, dst: number) { return this.pair(COPY, src, dst); }

  private async pair(cmd: number, a: number, b: number) {
    const r = await this.request(cmd, new Builder().u32(a).u32(b).done(), { timeoutMs: 8000 });
    const err = new DataView(r.buffer, r.byteOffset, r.byteLength).getInt32(8, true);
    if (err) throw new PedalError(`${cmd === MOVE ? 'move' : 'copy'} ${a} -> ${b} failed: ${errorText(err)}`);
  }

  /** delete stored preset `index` (protocol 22) */
  async erase(index: number) {
    const r = await this.request(ERASE, new Builder().u32(index).done(), { timeoutMs: 8000 });
    const err = new DataView(r.buffer, r.byteOffset, r.byteLength).getInt32(4, true);
    if (err) throw new PedalError(`preset ${index} was not deleted: ${errorText(err)}`);
  }

  // ------------------------------------------------------------------ the clock tree, the flash lock test
  /** the clock tree's registers (protocol 20): regs = {address: [value at start-up, value now]}, the core clock measured at start-up and
      after, and the pedal's own decoding as text */
  async clocks() {
    const r = await this.request(CLOCKS, undefined, { retries: 1 });
    if (r.length < 16) throw new PedalError('the clocks answer is too short');
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    const head = r[0], n = r[1], size = r[2];
    const regs: Record<number, [number, number]> = {};
    for (let k = 0; k < n; k++) regs[v.getUint32(head + size * k, true)] = [v.getUint32(head + size * k + 4, true), v.getUint32(head + size * k + 8, true)];
    return { regs, boot_hz: v.getUint32(4, true), core_hz: v.getUint32(8, true), diag: cstring(r.subarray(head + size * n)) };
  }

  /** the flash lock test of a WAVEOD_LOCK_TEST build */
  async lock_test() {
    const r = await this.request(LOCK_TEST, new Builder().u32(0x4b434f4c).done(), { timeoutMs: 20000 });
    if (r.length < 24) throw new PedalError('the lock test answer is too short');
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    const diff = v.getUint32(12, true), spot = v.getUint32(20, true);
    const reads = Array.from({ length: Math.floor((r.length - 24) / 3) }, (_, k) => [r[24 + 3 * k], r[25 + 3 * k], r[26 + 3 * k]]);
    return { state: v.getInt32(0, true), erase: v.getInt32(4, true), program: v.getInt32(8, true), changed_at: diff === 0xffffffff ? null : diff,
             restored: v.getInt32(16, true), spot: spot === 0xffffffff ? null : spot, reads };
  }

  // ------------------------------------------------------------------ the latency test (protocol 4)
  /** the pedal's last latency test: status, route, runs, level_db, min / max / mean (samples), match, total runs, buffers (samples), rate, ms */
  async latency_result() {
    const r = await this.request(LATENCY_GET);
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    const status = v.getUint8(4), mean = v.getFloat32(16, true), rate = v.getUint32(28, true);
    return { seq: v.getUint32(0, true), status, status_text: LAT_STATUS[status] ?? '?', route: v.getUint8(5), runs: v.getUint8(6), level_db: v.getInt8(7),
             min: v.getFloat32(8, true), max: v.getFloat32(12, true), mean, match: v.getFloat32(20, true), total: v.getUint16(24, true),
             buffers: v.getUint16(26, true), rate, ms: rate ? (mean * 1000) / rate : 0 };
  }

  /** run the pedal's latency test on a route (LAT_ROUTES' values) and wait for it: latency_result(). A cable route needs the cable
      plugged in and plays a click on that output */
  async measure_latency(route: number, progress?: (done: number, total: number) => void, cancel?: () => boolean, timeoutS = 60) {
    const r = await this.request(LATENCY, new Builder().u32(route).done());
    const err = new DataView(r.buffer, r.byteOffset, r.byteLength).getInt32(0, true);
    if (err) throw new PedalError(`the latency test did not start: ${errorText(err)}`);
    let waited = 0;
    for (;;) {
      await this.wait(250);
      waited += 0.25;
      const res = await this.latency_result();
      if (progress) progress(Math.min(res.runs + (res.status === LAT_BUSY ? 1 : 0), res.total), res.total);
      if (res.status !== LAT_BUSY) return res;
      if ((cancel && cancel()) || waited > timeoutS) {
        await this.request(LATENCY, new Builder().u32(0xffffffff).done());
        throw new PedalError(cancel && cancel() ? 'the latency test was cancelled' : 'the latency test did not finish');
      }
    }
  }

  // ------------------------------------------------------------------ waveod's effect library (protocol 5)
  /** where the library is: offset, capacity, total (0 = none), crc */
  async library_info() {
    const r = await this.request(LIB_INFO);
    const d = new DataView(r.buffer, r.byteOffset, r.byteLength);
    return { offset: d.getUint32(0, true), capacity: d.getUint32(4, true), total: d.getUint32(8, true), crc: d.getUint32(12, true) };
  }

  /** the effect modules installed (empty when there is none) */
  async library(progress?: (done: number, total: number) => void) {
    const i = await this.library_info();
    return Library.parse(i.total ? await this.dump(i.offset, i.total, progress) : new Uint8Array(0));
  }

  /** install a library image (Library.pack()): written sector by sector, then checked by the pedal, which reads it again and rebuilds
      the edited preset (its edits kept) */
  async write_library(img: Uint8Array, progress?: (done: number, total: number) => void) {
    const cap = (await this.library_info()).capacity;
    if (img.length > cap) throw new PedalError(`the library is ${img.length >> 10} KB and the pedal holds ${cap >> 10} KB`);
    for (let off = 0; off < img.length; off += LIB_SECTOR) {
      const chunk = img.subarray(off, off + LIB_SECTOR);
      const r = await this.request(LIB_WRITE, new Builder().u32(off).u32(chunk.length).bytes(chunk).done(), { timeoutMs: 10000 });
      const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
      const got = v.getUint32(0, true), err = v.getInt32(4, true);
      if (got !== off || err) throw new PedalError(`the library was not written at 0x${off.toString(16)}: ${errorText(err)}`);
      if (progress) progress(off + chunk.length, img.length);
    }
    const r = await this.request(LIB_COMMIT, new Builder().u32(img.length).done(), { timeoutMs: 20000 });
    const err = new DataView(r.buffer, r.byteOffset, r.byteLength).getInt32(0, true);
    if (err) throw new PedalError(`the pedal refused the library: ${errorText(err)}`);
  }

  // ------------------------------------------------------------------ Clone slots (the original's group 8)
  /** the names of the original's 10 Clone slots (its message; clones() has every slot) */
  async clone_names() {
    const r = await this.request(CLONE_NAMES);
    return Array.from({ length: ORIGINAL_CLONE_SLOTS }, (_, i) => cstring(r.subarray(80 + 17 * i, 80 + 17 * (i + 1))));
  }

  /** what the Clone slots hold (protocol 6; 20 slots, 10 on a firmware before them): kind (CLONE_*), named, name; for a NAM capture also
      sample_rate, loudness, crc, flags */
  async clones() {
    const r = await this.request(CLONES);
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    const out: Record<string, unknown>[] = [];
    for (let i = 0; i < Math.min(Math.floor(r.length / 40), CLONE_SLOTS); i++) {
      const kind = r[40 * i];
      const e: Record<string, unknown> = { slot: i, kind, named: !!r[40 * i + 1], name: cstring(r.subarray(40 * i + 20, 40 * i + 40)) };
      if (kind === CLONE_NAM || kind === CLONE_NAM_48K || kind === CLONE_NAM_BROKEN) {
        Object.assign(e, { sample_rate: v.getFloat32(40 * i + 4, true), loudness: v.getFloat32(40 * i + 8, true), crc: v.getUint32(40 * i + 12, true), flags: v.getUint32(40 * i + 16, true) });
      }
      out.push(e);
    }
    return out;
  }

  /** store `data` (up to 0x2000 - 48 bytes: a capture) in Clone slot `slot` (0..19) under `name`; the pedal rebuilds the chain. This
      replaces what the slot held */
  async write_clone(slot: number, name: string, data: Uint8Array) {
    if (!(slot >= 0 && slot < CLONE_SLOTS)) throw new PedalError(`there is no Clone slot ${slot}`);
    const r = await this.slotWrite(CLONE_DATA, CLONE_ACK, slot, name, 16, data);
    if (!r) throw new PedalError(`Clone slot ${slot + 1} was not written`);
  }

  private async slotWrite(cmd: number, ack: number, slot: number, name: string, max: number, data: Uint8Array) {
    const nb = Uint8Array.from(toLatin1(name).slice(0, max));
    const nm = new Uint8Array(20);
    nm.set(nb);
    const r = await this.request(cmd, new Builder().u32(slot).u32(0).u32(sum32(data)).bytes(nm).bytes(data).done(), { flag: FLAG_DATA, want: ack, timeoutMs: 10000 });
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    return v.getUint32(0, true) === slot && v.getUint32(4, true) !== 0;
  }

  // ------------------------------------------------------------------ user IRs (the original editor's group 4)
  /** the names of the 20 user IR slots (the directory's "User IR n" for one never written) */
  async ir_names() {
    const r = await this.request(IR_NAMES);
    return Array.from({ length: irs.SLOTS }, (_, i) => cstring(r.subarray(160 + 17 * i, 160 + 17 * (i + 1))));
  }

  /** what the 20 slots hold, read from the flash (the directory and the used blocks only) */
  user_irs() { return irs.user_slots((off, n) => this.dump(irs.FS_BASE + off, n)); }

  /** what the Clone slots hold, read from the flash: {slot: {name, data} or null} */
  clone_data(wanted?: number[]) { return irs.clone_slots((off, n) => this.dump(irs.CLONE_FS_BASE + off, n), wanted); }

  /** store `data` (irs.pack: 4096 bytes, 8192 for waveod-desktop at 48 kHz) in user IR slot `slot` (0..19) under `name`; the pedal rebuilds the chain */
  async write_ir(slot: number, name: string, data: Uint8Array) {
    if (!(slot >= 0 && slot < irs.SLOTS)) throw new PedalError(`there is no user IR slot ${slot}`);
    if (data.length !== irs.DATA_SIZE && data.length !== irs.DATA_SIZE_48) throw new PedalError(`an IR is ${irs.DATA_SIZE} bytes, not ${data.length}`);
    if (!(await this.slotWrite(IR_DATA, IR_ACK, slot, name, irs.NAME_MAX, data))) throw new PedalError(`IR slot ${slot + 1} was not written`);
  }

  /** a slot under a new name (the pedal does not answer: the names are read again to see it) */
  async rename_ir(slot: number, name: string) {
    if (!(slot >= 0 && slot < irs.SLOTS)) throw new PedalError(`there is no user IR slot ${slot}`);
    const nm = new Uint8Array(20);
    nm.set(Uint8Array.from(toLatin1(name).slice(0, irs.NAME_MAX)));
    await this.link.post(IR_RENAME, new Builder().u32(slot).bytes(nm).done());
  }

  /** the edited preset's control table and modulators from `data` (waveod's format holding a CONTROLS chunk and maybe a MODS one;
      modulators left out are off), played at once and not stored. Refused unless `index` is the preset that plays (protocol 23) */
  async live(index: number, data: Uint8Array) {
    const r = await this.request(LIVE, new Builder().u32(index).u32(data.length).bytes(data).done());
    const err = new DataView(r.buffer, r.byteOffset, r.byteLength).getInt32(4, true);
    if (err) throw new PedalError(`preset ${index} cannot play that: ${errorText(err)}`);
  }

  // ------------------------------------------------------------------ remote controls, the display (protocol 15)
  /** lay a state over the pedal's controls: buttons held (names of BUTTONS), turn detents for MENU, K1, K2, K3, touch undefined (the
      panel's), false (up at the last point) or [x, y] down, pots MASTER, EXP1, EXP2 as 0..4095 or null (the pedal's). Returns the pots as
      the pedal reads them (or null before v0.2.1) */
  async controls(buttons: (typeof BUTTONS)[number][] = [], turn = [0, 0, 0, 0], touch?: false | [number, number], pots: (number | null)[] = [null, null, null]) {
    let mask = 0;
    for (const b of buttons) {
      const i = BUTTONS.indexOf(b);
      if (i < 0) throw new PedalError(`no button ${b}`);
      mask |= 1 << i;
    }
    const [t, x, y] = touch === undefined ? [-1, 0, 0] : touch === false ? [0, 0, 0] : [1, touch[0], touch[1]];
    const q = new Builder().u32(mask);
    for (const d of turn) q.i32(d);
    q.i32(t).i32(x).i32(y);
    for (const p of pots) q.u16(p === null ? 0xffff : Math.max(0, Math.min(4095, Math.trunc(p))));
    q.u16(0);
    const r = await this.request(CONTROLS, q.done());
    if (r.length < 10) return null;
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    return [v.getUint16(4, true), v.getUint16(6, true), v.getUint16(8, true)];
  }

  /** the picture on the pedal's display: SCREEN_W x SCREEN_H pixels, 0x00RRGGBB words, as bytes */
  async screen() {
    const rows: Uint8Array[] = [];
    for (let y = 0; y < SCREEN_H; ) {
      const r = await this.request(SCREEN, new Builder().u32(y).u32(4).done(), { retries: 1 });
      const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
      const at = v.getUint32(0, true), n = v.getUint32(4, true);
      if (at !== y || !n) throw new PedalError(`screen: row ${y}`);
      rows.push(r.subarray(8, 8 + n * SCREEN_W * 4));
      y += n;
    }
    const out = new Uint8Array(rows.reduce((a, b) => a + b.length, 0));
    let at = 0;
    for (const r of rows) { out.set(r, at); at += r.length; }
    return out;
  }

  // ------------------------------------------------------------------ flash
  async read_flash(off: number, n: number): Promise<Uint8Array> {
    for (let attempt = 0; attempt < 4; attempt++) {
      let r: Uint8Array;
      try {
        r = await this.request(FLASH, new Builder().u32(off).u32(n).done());
      } catch (e) {
        if (!(e instanceof NotWaveod) || attempt === 3) throw e;
        await this.wait(200);
        continue;
      }
      const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
      if (v.getUint32(0, true) === off && v.getUint32(4, true) === n && r.length === 8 + n) return r.slice(8);
    }
    throw new PedalError(`the flash at 0x${off.toString(16)} could not be read`);
  }

  /** `length` bytes of the flash from `start`, in chunks of 8 KB */
  async dump(start: number, length: number, progress?: (done: number, total: number) => void, cancel?: () => boolean) {
    const out = new Uint8Array(length);
    let got = 0;
    for (let off = start; off < start + length; off += CHUNK) {
      if (cancel && cancel()) throw new Cancelled('cancelled');
      const part = await this.read_flash(off, Math.min(CHUNK, start + length - off));
      out.set(part, got);
      got += part.length;
      if (progress) progress(got, length);
    }
    return out;
  }

  // ------------------------------------------------------------------ favorites (protocol 17)
  /** the favorites in the pedal's order (by category, then name) */
  async favorites() {
    const out: { key: number; name: string; default: boolean; menu: number; index: number; id: number; missing: boolean }[] = [];
    let first = 0, total = 1;
    while (first < total) {
      const r = new Reader(await this.request(FAVORITES, new Builder().u32(first).done(), { retries: 1 }));
      total = r.u32();
      r.u32();
      const n = r.u8();
      for (let k = 0; k < n; k++) {
        const key = r.u8(), flags = r.u8(), menu = r.i8(), index = r.i16(), id = r.u32(), missing = r.u8();
        out.push({ key, name: r.text(), default: !!(flags & 1), menu, index, id, missing: !!missing });
      }
      if (!n) break;
      first += n;
    }
    return out;
  }

  /** favorite `key`'s record (empty when there is none) */
  async favorite_get(key: number) {
    const r = await this.request(FAV_GET, new Builder().u32(key).done(), { retries: 1 });
    const n = new DataView(r.buffer, r.byteOffset, r.byteLength).getUint32(4, true);
    return r.slice(8, 8 + n);
  }

  /** store a record as favorite `key` (FAV_NEW: a free one), an empty one deletes it; the key it went to */
  async favorite_put(key: number, rec: Uint8Array) {
    const r = await this.request(FAV_PUT, new Builder().u32(key).u32(rec.length).bytes(rec).done(), { timeoutMs: 8000 });
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    const err = v.getInt32(4, true);
    if (err) throw new PedalError(err === -2 && key === FAV_NEW ? 'there is no room for another favorite' : `the favorite was not stored: ${errorText(err)}`);
    return v.getUint32(0, true);
  }

  /** the edited preset's block in `slot` as a favorite record named `name` (not stored) */
  async favorite_of(slot: number, name: string) {
    const b = new TextEncoder().encode(name).subarray(0, 16);
    const r = await this.request(FAV_OF, new Builder().u32(slot).u8(b.length).bytes(b).done(), { retries: 1 });
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    if (v.getInt32(4, true)) throw new PedalError('the block cannot be made a favorite');
    return r.slice(12, 12 + v.getUint32(8, true));
  }

  /** favorite `key` into the block in `slot`, or a new block in the empty `cell`; the block's slot */
  async favorite_apply(key: number, slot = -1, cell = -1) {
    const r = await this.request(FAV_APPLY, new Builder().u32(key).i32(slot).i32(cell).done());
    const res = new DataView(r.buffer, r.byteOffset, r.byteLength).getInt32(4, true);
    if (res === -2) throw new PedalError('the pedal has not the model of that favorite');
    if (res < 0) throw new PedalError('the favorite could not be applied');
    return res;
  }

  /** a favorite record that is not stored (the block clipboard: one from favorite_of) into the block in `slot`, or a new block in the empty `cell` (protocol 19) */
  async apply_record(rec: Uint8Array, slot = -1, cell = -1) {
    const r = await this.request(FAV_APPLY, new Builder().u32(FAV_INLINE).i32(slot).i32(cell).u32(rec.length).bytes(rec).done());
    const res = new DataView(r.buffer, r.byteOffset, r.byteLength).getInt32(4, true);
    if (res === -2) throw new PedalError('the pedal has not the model of that block');
    if (res === -12) throw new PedalError('that is not a block of this pedal');
    if (res < 0) throw new PedalError('there is no room for the block');
    return res;
  }

  // ------------------------------------------------------------------ the chain screen (protocol 8)
  async rig() {
    const r = new Reader(await this.request(RIG));
    const out: Record<string, unknown> = { gen: r.u32(), loads: r.u32(), index: r.u16(), dirty: !!r.u8(), volume: r.u8(), tempo: r.u16() };
    out.route = { mode: r.u8(), split: r.u8(), merge: r.u8(), joints: Array.from({ length: 6 }, () => r.u8()) };
    const active = r.u8(), editing = !!r.u8();
    out.name = r.text();
    out.scene = { active, editing, names: Array.from({ length: 4 }, () => r.text()) };
    out.order = Array.from({ length: r.u8() }, () => r.i8());
    const blocks = [];
    for (let n = r.u8(); n > 0; n--) {
      const b: Record<string, unknown> = { slot: r.u8(), on: !!r.u8(), menu: r.i8(), index: r.i16(), id: r.u32(), cell: r.i8() };
      const kind = r.u8();
      Object.assign(b, { kind: kind < ITEM_KINDS.length ? ITEM_KINDS[kind] : '?', params: r.u8(), name: r.text(), type: r.text() });
      blocks.push(b);
    }
    out.blocks = blocks;
    for (; r.left(); ) {
      const tag = r.u8();
      if (tag === 1) {
        out.lanes = lanesOf(r);
      } else if (tag === 2) {
        out.bpm = r.u16();
        out.global_tempo = r.u16();
      } else if (tag === 3) {
        const on = Array.from({ length: 4 }, () => r.u16());
        const params = [];
        for (let n = r.u8(); n > 0; n--) {
          const slot = r.u8(), knob = r.u8();
          params.push({ slot, knob, values: Array.from({ length: 4 }, () => r.f32()) });
        }
        out.scenes = { on, params };
      } else {
        break;
      }
    }
    return out;
  }

  async block(slot: number): Promise<Param[]> {
    const r = new Reader(await this.request(BLOCK, new Builder().u32(slot).done()));
    const got = r.u32(), err = r.i32();
    if (got !== slot || err) throw new PedalError(`block ${slot} is not there`);
    return Array.from({ length: r.u8() }, (_, k) => paramOf(r, k));
  }

  async catalog(menu: number) {
    type CatalogParam = { knob: number; sync: number; min: number; max: number; step: number; def: number; name: string };
    const items: { index: number; id: number; kind: string; name: string; type: string; cost?: number; params?: CatalogParam[] }[] = [];
    let first = 0;
    for (;;) {
      const r = new Reader(await this.request(CATALOG, new Builder().u32(menu).u32(first).done()));
      r.u32();
      const count = r.u32();
      r.u32();
      const n = r.u8();
      for (let k = 0; k < n; k++) {
        const index = r.u16(), id = r.u32(), kind = r.u8();
        items.push({ index, id, kind: kind < ITEM_KINDS.length ? ITEM_KINDS[kind] : '?', name: r.text(), type: r.text() });
      }
      if (n && r.left() && r.u8() === 1) {              // the GP-150 box's: cost and parameters of each item above, in order
        for (const item of items.slice(items.length - n)) {
          item.cost = r.u8();
          item.params = Array.from({ length: r.u8() }, () => ({ knob: r.u8(), sync: r.u8(), min: r.f32(), max: r.f32(), step: r.f32(), def: r.f32(), name: r.text() }));
        }
      }
      if (!n || !items.length || items[items.length - 1].index + 1 >= count) return items;
      first = items[items.length - 1].index + 1;
    }
  }

  /** a live edit (EDIT_OP.*): {result, gen}, plus `param` for PARAM; `text` goes after the value (SCENE_NAME's or NAME's name) */
  async edit(op: number, a = 0, b = 0, c = 0, value = 0, text?: string) {
    const q = new Builder().u32(op).i32(a).i32(b).u32(c).f32(value);
    if (text !== undefined) {
      const t = new TextEncoder().encode(text).subarray(0, 255);
      q.u8(t.length).bytes(t);
    }
    const r = new Reader(await this.request(EDIT, q.done()));
    r.u32();
    const out: { result: number; gen: number; param?: Param } = { result: r.i32(), gen: r.u32() };
    if (op === EDIT_OP.PARAM && out.result === 0 && r.left()) out.param = paramOf(r, b);
    return out;
  }

  // ------------------------------------------------------------------ the GLOBAL screen's settings (protocol 9)
  async settings() { return settingsOf(await this.request(SETTINGS)); }

  /** change settings ({name: value}, 'eq' as {parameter: value}); the settings afterwards. The first one refused throws */
  async set_settings(changes: Record<string, number | Record<string, number>>) {
    const pairs: [number, number][] = [];
    for (const [name, v] of Object.entries(changes)) {
      if (name === 'eq') {
        for (const [k, x] of Object.entries(v as Record<string, number>)) pairs.push([SETTING_EQ + Number(k), x]);
      } else {
        if (!(name in SETTING_IDS)) throw new PedalError(`no setting named ${name}`);
        pairs.push([SETTING_IDS[name], Number(v)]);
      }
    }
    const q = new Builder().u32(pairs.length);
    for (const [i, x] of pairs) q.u32(i).f32(x);
    const r = await this.request(SETTINGS_PUT, q.done(), { timeoutMs: 8000 });
    const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
    const err = v.getInt32(0, true), bad = v.getUint32(4, true);
    const out = settingsOf(r.subarray(8));
    if (err) {
      const what = bad >= SETTING_EQ ? `EQ ${bad - SETTING_EQ}` : SETTING_NAMES.get(bad) ?? String(bad);
      throw new PedalError(`${what} was refused: ${SETTING_ERRORS[err] ?? `error ${err}`}`);
    }
    return out;
  }
}

export { hex };
