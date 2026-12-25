// The preset's control table (src/fw/preset_format.h struct preset_controls; chunk 11 of the preset format): port of
// studio/waveod_studio/controls.py without its texts (the names of keys, functions and links are the page's, translated there).
// Links "key -> what" per footswitch mode, and a name and LED colour per footswitch. The pedal's describe hands over the table
// as it plays it and the names of the blocks and parameters it can point at; the global table has the same format.
import { Out, latin1, toLatin1 } from './pack.ts';
import { Reader } from './reader.ts';

// keys
export const A = 0, B = 1, C = 2, D = 3, BANK_DOWN = 4, BANK_UP = 5;
export const COMBO = 6;                                 // .. +3: A+B, B+C, C+D, BANK- + BANK+
export const AGAIN = 10, TOE = 11, EXP1A = 12, EXP1B = 13, EXP2 = 14, MOD1 = 15;     // MOD1 .. +3: the preset's modulators
export const EXT1 = MOD1 + 4, EXT2 = MOD1 + 5;          // the EXP 2 jack's footswitches: every mode, any press
export const KEY_COUNT = EXT2 + 1;
export const MIDI_KEY = 0x80;
export const FOOTSWITCH_KEYS = 6;                       // the ones with a name and a colour
// modes (bits), when, actions, curves, flags
export const PRESET = 1, STOMP = 2, SCENE = 4, ALL = 7;
export const PRESS = 0, HOLD = 1, MOMENT = 2;
export const NONE = 0, FN = 1, BLOCK = 2, PARAM = 3, SCENE_ACT = 4, MIDI = 5, NOTHING = 6, MOD_TRIG = 7;
export const ACTION_COUNT = 8;
export const MOD_COUNT = 4;
export const LINEAR = 0, SLOW = 1, FAST = 2;
export const CF_ORDER = 1, CF_PC = 2, CF_ALT = 4;
export const WHEN_ALT = 0x80;
export const SCENE_NEXT = 0xfe, SCENE_PREV = 0xfd;
export const SCENE_COUNT = 4;
export const CONTROL_MAX = 48, LABEL_LEN = 8;
export const SLOTS = 12, KNOBS = 15;
export const TAG = 11;

export const midi_cc_ok = (cc: number) => cc > 0 && cc < 128 && cc !== 68 && cc !== 69;
export const is_midi = (key: number) => key >= MIDI_KEY;
export const is_pedal = (key: number) => key >= EXP1A && key <= EXP2;
/** a modulator of the preset (parameter links only, moved by the pedal's audio engine) */
export const is_mod = (key: number) => key >= MOD1 && key < MOD1 + 4;
/** a pedal, a MIDI CC or a modulator: its links follow a position (heel / toe values, a curve) */
export const sweeps = (key: number) => is_pedal(key) || is_midi(key) || is_mod(key);
/** the toe switch, the pedals and MIDI work in every mode */
export const every_mode = (key: number) => key >= TOE;
export const key_valid = (key: number) => (key >= 0 && key < KEY_COUNT) || (is_midi(key) && midi_cc_ok(key - MIDI_KEY));
/** every key but MIDI's, in the pedal's order */
export const keys = () => Array.from({ length: KEY_COUNT }, (_, i) => i);

export class Link {
  key: number; modes: number; when: number; action: number; slot: number; arg: number; curve: number; flags: number;
  off: number; on: number;
  constructor(key = A, modes = STOMP, when = PRESS, action = FN, slot = -1, arg = 0, curve = LINEAR, flags = 0, off = 0, on = 0) {
    this.key = key; this.modes = modes; this.when = when; this.action = action; this.slot = slot; this.arg = arg;
    this.curve = curve; this.flags = flags; this.off = off; this.on = on;
  }
  copy() { return new Link(this.key, this.modes, this.when, this.action, this.slot, this.arg, this.curve, this.flags, this.off, this.on); }
  equals(o: Link) {
    return this.key === o.key && this.modes === o.modes && this.when === o.when && this.action === o.action && this.slot === o.slot &&
           this.arg === o.arg && this.curve === o.curve && this.flags === o.flags && this.off === o.off && this.on === o.on;
  }
  get pc() { return this.action === MIDI && !!(this.flags & CF_PC); }
}

/** keymode bit: the preset's table sets the key's mode in `mode` (else the global table's counts) */
export const km_set = (mode: number) => mode << 4;

const six = <T>(x: T[] | undefined, fill: T) => Array.from({ length: FOOTSWITCH_KEYS }, (_, i) => x?.[i] ?? fill);

/** keymode[key]: a footswitch's mode per footswitch mode: the mode's bit = ALTERNATE (two functions, switched by holding the key
    2 s; press links only), clear = FREE; km_set(mode) = a preset's own. colour: the LED / card colour in preset and stomp mode,
    scene_colour in scene mode (0 = automatic) */
export class Table {
  links: Link[];
  colour: number[];
  label: string[];
  keymode: number[];
  scene_colour: number[];

  constructor(links: Link[] = [], colour?: number[], label?: string[], keymode?: number[], scene_colour?: number[]) {
    this.links = links.slice();
    this.colour = six(colour, 0);
    this.label = six(label, '');
    this.keymode = six(keymode, 0);
    this.scene_colour = six(scene_colour, 0);
  }

  copy() { return new Table(this.links.map((l) => l.copy()), this.colour, this.label, this.keymode, this.scene_colour); }

  /** the key's mode here: 1 ALTERNATE, 0 FREE, -1 the global table's (a preset that did not set it) */
  mode_of(key: number, mode: number, glob = false) {
    if (key >= FOOTSWITCH_KEYS) return 0;
    if (!glob && !(this.keymode[key] & km_set(mode))) return -1;
    return this.keymode[key] & mode ? 1 : 0;
  }

  set_mode(key: number, mode: number, value: number) {
    let m = this.keymode[key] & ~(mode | km_set(mode));
    if (value >= 0) m |= km_set(mode) | (value ? mode : 0);
    this.keymode[key] = m;
  }

  // ------------------------------------------------------------------ the chunk (fw/wv_preset.c)
  /** the chunk's body */
  encode(): Uint8Array {
    const o = new Out().u8(this.links.length);
    for (const l of this.links) {
      const when = l.when | (l.key < FOOTSWITCH_KEYS && l.flags & CF_ALT ? WHEN_ALT : 0);
      o.u8(l.key).u8(l.modes).u8(when).u8(l.action).i8(l.slot).u8(l.arg);
      if (sweeps(l.key) || l.action === MIDI) o.u8(l.curve).u8(l.flags);
      if (l.action === PARAM || l.action === MIDI) o.f32(l.off).f32(l.on);
    }
    for (let k = 0; k < FOOTSWITCH_KEYS; k++) {
      const name = toLatin1(this.label[k]).slice(0, LABEL_LEN);
      o.u8(this.colour[k]).u8(name.length).bytes(name);
    }
    for (const m of this.keymode) o.u8(m & 0x77);
    for (const c of this.scene_colour) o.u8(c & 7);
    return Uint8Array.from(o.b);
  }

  /** the chunk's body, as the firmware reads it (links it would drop are dropped); null = malformed */
  static decode(b: Uint8Array): Table | null {
    if (b.length < 1) return null;
    const v = new DataView(b.buffer, b.byteOffset, b.byteLength);
    const t = new Table();
    let at = 1;
    for (let n = b[0]; n > 0; n--) {
      if (at + 6 > b.length) return null;
      const key = b[at], modes = b[at + 1];
      let when = b[at + 2];
      const action = b[at + 3], slot = v.getInt8(at + 4), arg = b[at + 5];
      const alt = !!(when & WHEN_ALT) && key < FOOTSWITCH_KEYS;
      when &= ~WHEN_ALT;
      const l = new Link(key, modes, when, action, slot, arg);
      at += 6;
      if (sweeps(key) || action === MIDI) {
        if (at + 2 > b.length) return null;
        l.curve = b[at] < 3 ? b[at] : LINEAR;
        l.flags = b[at + 1];
        at += 2;
      }
      if (action === PARAM || action === MIDI) {
        if (at + 8 > b.length) return null;
        l.off = v.getFloat32(at, true);
        l.on = v.getFloat32(at + 4, true);
        at += 8;
      }
      l.flags = (l.flags & ~CF_ALT) | (alt ? CF_ALT : 0);
      const midiOk = action === MIDI && slot >= 0 && slot < 16 && arg < 128 && l.off >= 0 && l.off <= 127 && l.on >= 0 && l.on <= 127;
      const modOk = action === MOD_TRIG && arg < MOD_COUNT && !(key >= MOD1 && key < MOD1 + 4);
      if (key_valid(key) && action > NONE && action < ACTION_COUNT && when <= MOMENT &&
          (action === FN || action === SCENE_ACT || action === NOTHING || midiOk || modOk ||
           (action !== MIDI && action !== MOD_TRIG && slot >= 0 && slot < SLOTS)) &&
          (action !== PARAM || (l.flags & CF_ORDER) || arg < KNOBS) && t.links.length < CONTROL_MAX) {
        t.links.push(l);
      }
    }
    for (let k = 0; k < FOOTSWITCH_KEYS; k++) {
      if (at + 2 > b.length || at + 2 + b[at + 1] > b.length) break;
      t.colour[k] = b[at];
      const name = b.subarray(at + 2, at + 2 + Math.min(b[at + 1], LABEL_LEN));
      const z = name.indexOf(0);
      t.label[k] = latin1(z < 0 ? name : name.subarray(0, z));
      at += 2 + b[at + 1];
    }
    for (let k = 0; k < FOOTSWITCH_KEYS && at < b.length; k++) t.keymode[k] = b[at++] & 0x77;     // firmware from before them: none
    for (let k = 0; k < FOOTSWITCH_KEYS && at < b.length; k++) t.scene_colour[k] = b[at++] & 7;    // older: none, automatic
    return t;
  }

  // ------------------------------------------------------------------ queries
  /** table indexes of key's links in `mode` (a bit; every mode for the keys that have no modes) */
  of(key: number, mode = ALL): number[] {
    const out: number[] = [];
    this.links.forEach((l, i) => { if (l.key === key && (every_mode(key) || l.modes & mode)) out.push(i); });
    return out;
  }

  midi_keys(): number[] { return [...new Set(this.links.filter((l) => is_midi(l.key)).map((l) => l.key))].sort((a, b) => a - b); }

  /** table indexes of a key's group in `mode`: the press (and while down) links, or the long press ones */
  group(key: number, mode: number, hold: boolean | number): number[] {
    return this.of(key, mode).filter((i) => (this.links[i].when === HOLD) === !!hold);
  }

  /** the whole chunk (tag, length, body), as the global table travels */
  chunk(): Uint8Array {
    const body = this.encode();
    const out = new Uint8Array(3 + body.length);
    out[0] = TAG;
    out[1] = body.length & 255;
    out[2] = body.length >> 8;
    out.set(body, 3);
    return out;
  }

  static from_chunk(b: Uint8Array): Table | null {
    if (b.length < 3 || b[0] !== TAG) return null;
    const n = b[1] | (b[2] << 8);
    return 3 + n > b.length ? null : Table.decode(b.subarray(3, 3 + n));
  }

  /** link i made `mode`'s own: a link shared with other modes splits (the copy right after it), like the pedal's links screen; its index */
  own(i: number, mode: number): number {
    const l = this.links[i];
    if (every_mode(l.key) || l.modes === mode) return i;
    if (this.links.length >= CONTROL_MAX) throw new RangeError(`the table is full (${CONTROL_MAX} links)`);
    const c = l.copy();
    c.modes = mode;
    l.modes &= ~mode;
    this.links.splice(i + 1, 0, c);
    return i + 1;
  }

  add(link: Link): number {
    if (this.links.length >= CONTROL_MAX) throw new RangeError(`the table is full (${CONTROL_MAX} links)`);
    this.links.push(link);
    return this.links.length - 1;
  }

  /** the link out of `mode` (out of the table when that was its only mode) */
  remove(i: number, mode: number) {
    const l = this.links[i];
    if (!every_mode(l.key) && l.modes !== mode && l.modes & mode) l.modes &= ~mode;
    else this.links.splice(i, 1);
  }
}

/** whether a link may be in the global table (nothing tied to a preset's blocks) */
export const global_ok = (link: Link) => link.action === FN || link.action === SCENE_ACT || link.action === MIDI;

/** indexes in the global table `glob` of key's links that run in a preset with `table`: the groups (press, long press) the preset has no link in */
export function inherited(table: Table, glob: Table | null, key: number, mode: number): number[] {
  if (!glob) return [];
  return [false, true].flatMap((hold) => (table.group(key, mode, hold).length ? [] : glob.group(key, mode, hold)));
}

/** [link, from_global] key does in `mode` (NOTHING links left out) */
export function runs(table: Table, glob: Table | null, key: number, mode: number): [Link, boolean][] {
  const out: [Link, boolean][] = table.of(key, mode).map((i) => [table.links[i], false]);
  for (const i of inherited(table, glob, key, mode)) out.push([glob!.links[i], true]);
  return out.filter(([l]) => l.action !== NOTHING);
}

/** a link that does nothing yet: the editor gives it a destination */
export const new_link = (key: number, mode: number) => new Link(key, every_mode(key) ? ALL : mode, PRESS, FN, -1, 0);

// ---------------------------------------------------------------------- blocks and parameters (describe)
export class Param {
  index: number; knob: number; name: string; min: number; max: number; step: number;
  constructor(index: number, knob: number, name: string, min: number, max: number, step: number) {
    this.index = index; this.knob = knob; this.name = name; this.min = min; this.max = max; this.step = step;
  }
  quantize(v: number): number {
    const step = this.step > 0 ? this.step : 1;
    v = Math.min(Math.max(v, this.min), this.max);
    const n = Math.trunc((v - this.min) / step + 0.5);
    return Math.min(this.min + n * step, this.max);
  }
}

export class Block {
  slot: number; menu: number; name: string; params: Param[];
  constructor(slot: number, menu: number, name: string, params: Param[]) { this.slot = slot; this.menu = menu; this.name = name; this.params = params; }
  by_knob(knob: number) { return this.params.find((p) => p.knob === knob) ?? null; }
}

/** describe's answer -> {index, origin, table, blocks} (Pedal.describe); origin < 0: the preset is not there */
export function parse_describe(r: Uint8Array): { index: number; origin: number; table: Table | null; blocks: Block[] } {
  const rd = new Reader(r);
  const index = rd.u32(), origin = rd.i32();
  if (origin < 0) return { index, origin, table: null, blocks: [] };
  const tag = rd.u8(), n = rd.u16();
  if (tag !== TAG) throw new Error('describe: control table missing');
  const table = Table.decode(rd.bytes(n));
  const blocks: Block[] = [];
  for (let count = rd.u8(); count > 0; count--) {
    const slot = rd.u8(), menu = rd.i8(), ln = rd.u8();
    const name = latin1(rd.bytes(ln));
    const params: Param[] = [];
    for (let k = 0, np = rd.u8(); k < np; k++) {
      const knob = rd.u8(), pn = rd.u8();
      const pname = latin1(rd.bytes(pn));
      params.push(new Param(k, knob, pname, rd.f32(), rd.f32(), rd.f32()));
    }
    blocks.push(new Block(slot, menu, name, params));
  }
  return { index, origin, table, blocks };
}

// ---------------------------------------------------------------------- editing (model/control.c)
/** the Param a parameter link moves, or null */
export function link_param(link: Link, blocks: Block[]): Param | null {
  const blk = blocks.find((b) => b.slot === link.slot);
  if (!blk || link.action !== PARAM) return null;
  if (link.flags & CF_ORDER) return link.arg < blk.params.length ? blk.params[link.arg] : null;
  return blk.by_knob(link.arg);
}

/** make link a parameter link to `param` of `block` with the pedal's defaults: a pedal or a MIDI CC sweeps the whole range, a key
    goes from the value now (knobs: the slot's knob values) to the other end */
export function set_param(link: Link, block: Block, param: Param, knobs?: number[]) {
  link.action = PARAM;
  link.slot = block.slot;
  link.arg = param.knob;
  link.flags &= ~(CF_ORDER | CF_PC);
  if (sweeps(link.key)) {
    link.off = param.min;
    link.on = param.max;
  } else {
    const now = knobs && param.knob < knobs.length ? knobs[param.knob] : param.min;
    link.off = now;
    link.on = now < param.max ? param.max : param.min;
  }
}

/** make link a MIDI out link with the pedal's defaults (control_set_midi) */
export function set_midi(link: Link, program: boolean) {
  const channel = link.action === MIDI ? link.slot & 15 : 0;
  link.action = MIDI;
  link.slot = channel;
  link.arg = program ? 0 : is_midi(link.key) ? link.key - MIDI_KEY : 80;
  link.flags = program ? CF_PC : 0;
  link.off = 0;
  link.on = 127;
}

/** a block, scene or function link */
export function set_simple(link: Link, action: number, slot: number, arg: number) {
  link.action = action;
  link.slot = action === BLOCK ? slot : -1;
  link.arg = arg;
  link.flags = 0;
}

