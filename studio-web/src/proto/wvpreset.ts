// waveod's preset format (src/fw/wv_preset.h): port of studio/waveod_studio/wvpreset.py.
//   "WP" u8 version u8 flags, then chunks {u8 tag, u16 length, bytes}
// A Preset keeps every chunk as it came (unknown tags too), so editing a field and encoding again never loses what a newer
// firmware stored; the known chunks are also decoded into fields.

export const NAME = 1, STYLE = 2, MAIN = 3, SLOT = 4, QK = 5, EXP = 6, CTRL = 7, FS = 8, ROUTE = 9, SCENES = 10, CONTROLS = 11, MODS = 12;
export const SLOTS = 12, KNOBS = 15, NAME_LEN = 17, STYLE_LEN = 10, SCENE_COUNT = 4;
export const ROUTE_MODES = ['série', 'paralelo', 'dual L/R'] as const;
export const MOD_COUNT = 4, MOD_STEPS = 16, MOD_BYTES = 32;
export const MOD_TYPES = ['off', 'lfo', 'env', 'seq', 'adsr'] as const;
export const MOD_SHAPES = ['sine', 'triangle', 'square', 'saw up', 'saw down', 'random', 'smooth'] as const;
export const MOD_TRIGS = ['hold', 'latch', 'shot'] as const;

import { Out, clamp, latin1, roundEven, toLatin1 } from './pack.ts';

export class FormatError extends Error {}

export type ModType = (typeof MOD_TYPES)[number];
export interface Mod {
  type: ModType; shape: string; sync: number; rate: number; steps: number; phase: number; glide: number; sens: number;
  attack: number; release: number; step: number[]; decay: number; hold: number; sustain: number; trig: string; curve: number[];
  retrig: number;
}

/** a modulator as the pedal starts one of that type (preset_mod_default) */
export function mod_default(type: ModType): Mod {
  const adsr = type === 'adsr';
  return { type, shape: 'sine', sync: 0, rate: 1.0, steps: 8, phase: 0, glide: 0, sens: 0, attack: adsr ? 50 : 10, release: adsr ? 400 : 200,
           step: Array.from({ length: MOD_STEPS }, (_, i) => Math.floor(((i % 8) * 100) / 7)), decay: 250, hold: 0, sustain: 60,
           trig: 'hold', curve: [0, 0, 0], retrig: 0 };
}

export interface Slot { slot: number; on: number; menu: number; index: number; id: number; knobs: number[] }
export interface Scene { name: string; on: Record<number, boolean> }
export interface Scenes { active: number; scenes: Scene[]; params: { slot: number; knob: number; values: number[] }[] }

export class Preset {
  version: number;
  flags: number;
  chunks: [number, Uint8Array][];

  constructor(chunks: [number, Uint8Array][] = [], version = 1, flags = 0) {
    this.version = version;
    this.flags = flags;
    this.chunks = chunks.slice();
  }

  // ------------------------------------------------------------------ chunks
  chunk(tag: number): Uint8Array | null { return this.chunks.find(([t]) => t === tag)?.[1] ?? null; }

  set_chunk(tag: number, body: Uint8Array) {
    const i = this.chunks.findIndex(([t]) => t === tag);
    if (i >= 0) this.chunks[i] = [tag, Uint8Array.from(body)];
    else this.chunks.push([tag, Uint8Array.from(body)]);
  }

  // ------------------------------------------------------------------ fields
  get name(): string { return latin1(this.chunk(NAME) ?? new Uint8Array(0)); }
  set name(v: string) { this.set_chunk(NAME, Uint8Array.from(toLatin1(v).slice(0, NAME_LEN))); }
  get style(): string { return latin1(this.chunk(STYLE) ?? new Uint8Array(0)); }
  set style(v: string) { this.set_chunk(STYLE, Uint8Array.from(toLatin1(v).slice(0, STYLE_LEN))); }

  /** volume, pan, BPM, FX loop, EXP 1 group, chain length, order (or null) */
  main() {
    const b = this.chunk(MAIN);
    if (!b || b.length < 7 + SLOTS) return null;
    const v = new DataView(b.buffer, b.byteOffset, b.byteLength);
    const count = b[6];
    const order = Array.from(b.subarray(7, 7 + SLOTS), (x) => (x > 127 ? x - 256 : x));
    return { volume: b[0], pan: v.getInt8(1), bpm: v.getUint16(2, true), fx_loop: b[4], exp_group: b[5], count, order: order.slice(0, count) };
  }

  get volume(): number | null { return this.main()?.volume ?? null; }
  /** the preset volume, 0..100 (50 = unity: the engine plays volume x 0.02 after the chain) */
  set volume(value: number) {
    const b = this.chunk(MAIN);
    if (!b) throw new FormatError('the preset has no MAIN chunk');
    const out = Uint8Array.from(b);
    out[0] = clamp(roundEven(value), 0, 100);
    this.set_chunk(MAIN, out);
  }
  get bpm(): number | null { return this.main()?.bpm ?? null; }

  slots(): Slot[] {
    const out: Slot[] = [];
    for (const [t, b] of this.chunks) {
      if (t !== SLOT || b.length < 10) continue;
      const v = new DataView(b.buffer, b.byteOffset, b.byteLength);
      const n = Math.min(b[9], (b.length - 10) >> 2);
      out.push({ slot: b[0], on: b[1], menu: v.getInt8(2), index: v.getInt16(3, true), id: v.getUint32(5, true),
                 knobs: Array.from({ length: n }, (_, k) => v.getFloat32(10 + 4 * k, true)) });
    }
    return out;
  }

  /** the used slots in signal order */
  chain(): Slot[] {
    const m = this.main();
    const by = new Map(this.slots().map((s) => [s.slot, s]));
    return (m ? m.order : []).filter((i) => by.has(i)).map((i) => by.get(i)!);
  }

  route_mode(): string {
    const b = this.chunk(ROUTE);
    return b && b.length > 1 && b[1] < ROUTE_MODES.length ? ROUTE_MODES[b[1]] : ROUTE_MODES[0];
  }

  /** the scenes; a preset without the chunk has SCENE_COUNT scenes equal to its blocks (as the firmware reads it) */
  scenes(): Scenes {
    const used: Record<number, boolean> = {};
    for (const s of this.slots()) if (s.menu >= 0) used[s.slot] = !!s.on;
    const plain = (): Scenes => ({ active: 0, params: [], scenes: Array.from({ length: SCENE_COUNT }, () => ({ name: '', on: { ...used } })) });
    const b = this.chunk(SCENES);
    if (!b || b.length < 2) return plain();
    const v = new DataView(b.buffer, b.byteOffset, b.byteLength);
    const active = b[0], count = b[1];
    let at = 2;
    const scenes: Scene[] = [];
    for (let i = 0; i < count; i++) {
      if (at + 3 > b.length || at + 3 + b[at + 2] > b.length) return plain();
      const mask = v.getUint16(at, true), n = b[at + 2];
      const on: Record<number, boolean> = {};
      for (const s of Object.keys(used)) on[Number(s)] = !!((mask >> Number(s)) & 1);
      scenes.push({ name: latin1(b.subarray(at + 3, at + 3 + n)), on });
      at += 3 + n;
    }
    if (!scenes.length) return plain();
    while (scenes.length < SCENE_COUNT) scenes.push({ name: '', on: { ...scenes[0].on } });
    if (active < scenes.length) scenes[active].on = { ...used };       // the slots are what plays
    const params: Scenes['params'] = [];
    if (at < b.length) {
      for (let k = b[at]; k > 0; k--) {
        const atV = at + 1 + 2;
        if (atV + 4 * count > b.length) break;
        params.push({ slot: b[at + 1], knob: b[at + 2], values: Array.from({ length: count }, (_, j) => v.getFloat32(atV + 4 * j, true)) });
        at += 2 + 4 * count;
      }
    }
    return { active: active < SCENE_COUNT ? active : 0, scenes: scenes.slice(0, SCENE_COUNT), params };
  }

  /** store scenes() as given. The firmware plays the slots: the active scene's blocks must match them */
  set_scenes(sc: Scenes) {
    const o = new Out().u8(sc.active).u8(sc.scenes.length);
    for (const scene of sc.scenes) {
      const name = toLatin1(scene.name).slice(0, 10);
      let mask = 0;
      for (const [s, on] of Object.entries(scene.on)) if (on) mask += 2 ** Number(s);
      o.u16(mask).u8(name.length).bytes(name);
    }
    o.u8(sc.params.length);
    for (const p of sc.params) {
      o.u8(p.slot).u8(p.knob);
      for (const x of p.values) o.f32(x);
    }
    this.set_chunk(SCENES, Uint8Array.from(o.b));
  }

  /** the modulators (struct preset_mod): MOD_COUNT objects ('off' when unused); an ADSR's decay, hold, sustain, trig, curve and
      retrig are stored instead of the steps (the others keep mod_default's) */
  mods(): Mod[] {
    const out = Array.from({ length: MOD_COUNT }, () => mod_default('off'));
    const b = this.chunk(MODS) ?? new Uint8Array(0);
    const v = new DataView(b.buffer, b.byteOffset, b.byteLength);
    for (let at = 0; at + MOD_BYTES <= b.length; at += MOD_BYTES) {
      const i = b[at], typ = b[at + 1], shape = b[at + 2];
      if (i >= MOD_COUNT || typ >= MOD_TYPES.length) continue;
      const m = mod_default(MOD_TYPES[typ]);
      Object.assign(m, { shape: shape < MOD_SHAPES.length ? MOD_SHAPES[shape] : 'sine', sync: b[at + 3], rate: v.getFloat32(at + 4, true),
                         steps: b[at + 8], phase: b[at + 9], glide: b[at + 10], sens: v.getInt8(at + 11),
                         attack: v.getUint16(at + 12, true), release: v.getUint16(at + 14, true) });
      if (m.type === 'adsr') {
        const trig = b[at + 21];
        Object.assign(m, { decay: v.getUint16(at + 16, true), hold: v.getUint16(at + 18, true), sustain: Math.min(b[at + 20], 100),
                           trig: trig < MOD_TRIGS.length ? MOD_TRIGS[trig] : 'hold',
                           curve: [v.getInt8(at + 22), v.getInt8(at + 23), v.getInt8(at + 24)].map((c) => clamp(c, -100, 100)),
                           retrig: b[at + 25] !== 0 ? 1 : 0 });
      } else {
        m.step = Array.from(b.subarray(at + 16, at + 16 + MOD_STEPS));
      }
      out[i] = m;
    }
    return out;
  }

  /** store mods() as given (the chunk is left out when every one is off) */
  set_mods(mods: Mod[]) {
    const o = new Out();
    mods.slice(0, MOD_COUNT).forEach((m, i) => {
      if (m.type === 'off') return;
      const type = MOD_TYPES.indexOf(m.type), shape = MOD_SHAPES.indexOf(m.shape as (typeof MOD_SHAPES)[number]);
      if (type < 0 || shape < 0) throw new FormatError(`unknown modulator ${m.type} / ${m.shape}`);
      o.u8(i).u8(type).u8(shape).u8(m.sync).f32(m.rate).u8(m.steps).u8(m.phase).u8(m.glide).i8(m.sens).u16(m.attack).u16(m.release);
      if (m.type === 'adsr') {
        const d = { ...mod_default('adsr'), ...m };
        const curve = [...d.curve, 0, 0, 0].slice(0, 3);
        const trig = MOD_TRIGS.indexOf(d.trig as (typeof MOD_TRIGS)[number]);
        if (trig < 0) throw new FormatError(`unknown trigger ${d.trig}`);
        o.u16(d.decay).u16(d.hold).u8(d.sustain).u8(trig).i8(curve[0]).i8(curve[1]).i8(curve[2]).u8(d.retrig ? 1 : 0).pad(6);
      } else {
        o.bytes([...m.step, ...new Array(MOD_STEPS).fill(0)].slice(0, MOD_STEPS));
      }
    });
    this.chunks = this.chunks.filter(([t]) => t !== MODS);
    if (o.b.length) this.chunks.push([MODS, Uint8Array.from(o.b)]);
  }

  /** store a control table (controls.Table). The chunk then wins over the original's footswitch fields */
  set_controls(table: { encode(): Uint8Array }) { this.set_chunk(CONTROLS, table.encode()); }

  // ------------------------------------------------------------------ bytes
  encode(): Uint8Array {
    const o = new Out().bytes([0x57, 0x50, this.version, this.flags]);
    for (const [tag, body] of this.chunks) o.u8(tag).u16(body.length).bytes(body);
    return Uint8Array.from(o.b);
  }

  static decode(data: Uint8Array): Preset {
    if (data.length < 4 || data[0] !== 0x57 || data[1] !== 0x50 || data[2] < 1) throw new FormatError('not a waveod preset');
    const p = new Preset([], data[2], data[3]);
    let at = 4;
    while (at + 3 <= data.length) {
      const tag = data[at], n = data[at + 1] | (data[at + 2] << 8);
      if (at + 3 + n > data.length) throw new FormatError(`chunk ${tag} is cut short`);
      p.chunks.push([tag, data.slice(at + 3, at + 3 + n)]);
      at += 3 + n;
    }
    return p;
  }
}

/** the pedal's numbering: 4 presets per bank, 01A .. 60D */
export function preset_label(i: number): string {
  return String(Math.floor(i / 4) + 1).padStart(2, '0') + 'ABCD'[i % 4];
}
