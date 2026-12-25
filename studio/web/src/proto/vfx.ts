// The VFX effects of the GP-150's engine (the pedal and the box), in group 0xF: the messages of engine/gp150/box_msgs.h. The container
// and its parts are the VFX specification's (vfx-guitar-plugin-spec); here are only the answers that list and install them.

import { crc32 } from './pack.ts';

export const VFX_SLOTS = 150;
export const VFX_ROOM = 7980;                 // the largest container, or part of one, in a slot
export const VFX_BLOCKS = ['gate', 'wah', 'drive', 'amp', 'cab', 'eq', 'mod', 'delay', 'reverb'];   // the specification's, 0..8

/** enum vfx_status of engine/gp150/vfx.h */
export const VFX_STATUS = ['stored', 'there is no such slot', 'too large for a slot', 'not a VFX container', 'wrong CRC',
  'not for this engine', 'not an effect of a known block', 'the flash did not take it', 'the effect cannot be loaded'];

export interface VfxSlot {
  slot: number;
  state: 'whole' | 'empty' | 'part';
  room: number;
  id?: number;
  block?: number;
  part?: number;        // of a part: its place, from 1
  parts?: number;       // and how many there are
  name?: string;
}

export interface VfxSlots { version: number; abi: number; target: string; slots: VfxSlot[]; parts: number }

function cstr(b: Uint8Array, at: number): [string, number] {
  let e = at;
  while (e < b.length && b[e] !== 0) e++;
  return [new TextDecoder('latin1').decode(b.subarray(at, e)), e + 1];
}

/** the answer to 0x1F000030: the specification's 0x1003 */
export function parseSlots(r: Uint8Array): VfxSlots {
  if (r.length < 24) throw new Error('the slot list is too short');
  const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
  const count = v.getUint16(20, true);
  const out: VfxSlots = { version: v.getUint16(0, true), abi: v.getUint16(2, true), target: cstr(r.subarray(4, 20), 0)[0], parts: v.getUint16(22, true), slots: [] };
  for (let i = 0, at = 24; i < count && at + 40 <= r.length; i++, at += 40) {
    const kind = v.getUint16(at + 2, true);
    const s: VfxSlot = { slot: v.getUint16(at, true), state: kind === 1 ? 'empty' : kind === 2 ? 'part' : 'whole', room: v.getUint32(at + 4, true) };
    if (s.state !== 'empty') {
      s.id = v.getUint32(at + 8, true);
      s.block = r[at + 12];
      if (s.state === 'part') { s.part = r[at + 13]; s.parts = r[at + 14]; }
      s.name = cstr(r.subarray(at + 16, at + 40), 0)[0];
    }
    out.slots.push(s);
  }
  return out;
}

export interface VfxKnob { name: string; min: number; max: number; step: number; default: number; position: number; unit: number;
  synced: boolean; hidden: boolean; division: number | null }

export interface VfxAbout {
  block: number;
  index: number;
  count: number;           // effects in that block's list
  installed: boolean;      // the one at `index` is an installed one
  whole: boolean;          // the list is the whole catalogue (the box's)
  effect: null | { id: number; cost: number; name: string; type: string; knobs: VfxKnob[] };
}

/** the answer to 0x1F000031 (the same body as the specification's 0x1004) */
export function parseAbout(r: Uint8Array): VfxAbout {
  if (r.length < 8) throw new Error('the effect answer is too short');
  const v = new DataView(r.buffer, r.byteOffset, r.byteLength);
  const out: VfxAbout = { block: r[0], index: v.getUint16(2, true), count: v.getUint16(4, true), installed: !!(r[1] & 1), whole: !!(r[1] & 2), effect: null };
  if (r.length <= 8 + 8) return out;
  const e = r.subarray(8);
  const ev = new DataView(e.buffer, e.byteOffset, e.byteLength);
  const n = e[6];
  let [name, at] = cstr(e, 8);
  let type: string;
  [type, at] = cstr(e, at);
  const knobs: VfxKnob[] = [];
  for (let i = 0; i < n && at < e.length; i++) {
    let kn: string;
    [kn, at] = cstr(e, at);
    if (at + 22 > e.length) break;
    knobs.push({ name: kn, min: ev.getFloat32(at, true), max: ev.getFloat32(at + 4, true), step: ev.getFloat32(at + 8, true),
      default: ev.getFloat32(at + 12, true), position: e[at + 16], unit: e[at + 17], synced: !!(e[at + 18] & 1), hidden: !!(e[at + 18] & 2),
      division: e[at + 19] === 0xff ? null : e[at + 19] });
    at += 22;
  }
  out.effect = { id: ev.getUint32(0, true), cost: e[5], name, type, knobs };
  return out;
}

const HEADER = 64, PART_HEADER = 80, MAX_PARTS = 8;

/** the container a `.vfx` file holds for the GP-150 */
export function readVfx(file: Uint8Array): Uint8Array {
  let doc: { format?: string; builds?: { target?: string; abi?: unknown; binary?: { data?: string } }[] };
  try { doc = JSON.parse(new TextDecoder().decode(file)); } catch { throw new Error('not a .vfx file'); }
  if (!Array.isArray(doc?.builds)) throw new Error('not a .vfx file');
  const data = doc.builds.find((b) => b.target === 'gp150' && Number(b.abi) === 1)?.binary?.data;
  if (!data) throw new Error('this .vfx file has no build for the GP-150');
  const out = Uint8Array.from(atob(data), (c) => c.charCodeAt(0));
  if (out.length <= HEADER || latin(out, 0, 4) !== 'VFX\0') throw new Error('not a VFX container');
  return out;
}

const latin = (b: Uint8Array, at: number, n: number) => String.fromCharCode(...b.subarray(at, at + n));

/** a container as it goes into slots: itself, or its parts (spec/06-container.md) when it is larger than one */
export function splitContainer(c: Uint8Array): Uint8Array[] {
  if (c.length <= VFX_ROOM) return [c];
  const room = (VFX_ROOM - PART_HEADER) & ~3, count = Math.ceil(c.length / room);
  if (count > MAX_PARTS) throw new Error(`the effect is too large: ${c.length} bytes`);
  const whole = new DataView(c.buffer, c.byteOffset, c.byteLength).getUint32(12, true);
  return Array.from({ length: count }, (_, i) => {
    const data = c.subarray(i * room, (i + 1) * room), out = new Uint8Array(PART_HEADER + data.length), v = new DataView(out.buffer);
    out.set(c.subarray(0, HEADER));
    out.set([0x56, 0x46, 0x58, 0x50]);                  // VFXP
    v.setUint16(4, 1, true);
    v.setUint16(6, PART_HEADER, true);
    v.setUint32(8, out.length, true);
    v.setUint32(12, 0, true);
    out[HEADER] = i;
    out[HEADER + 1] = count;
    v.setUint32(68, c.length, true);
    v.setUint32(72, whole, true);
    out.set(data, PART_HEADER);
    v.setUint32(12, crc32(out), true);
    return out;
  });
}

export interface PedalVfx { id: number; block: number; name: string; slots: number[]; complete: boolean }

/** the slots in use, one entry per effect */
export function installedVfx(s: VfxSlots): PedalVfx[] {
  const by = new Map<string, PedalVfx & { have: Set<number>; need: number }>();
  for (const x of s.slots) {
    if (x.state === 'empty' || x.id === undefined) continue;
    const key = `${x.block}:${x.id}`;
    const e = by.get(key) ?? { id: x.id, block: x.block!, name: x.name ?? '', slots: [], complete: false, have: new Set<number>(), need: 1 };
    e.slots.push(x.slot);
    if (x.state === 'whole') e.complete = true;
    else { e.have.add(x.part!); e.need = x.parts!; }
    by.set(key, e);
  }
  return [...by.values()].map(({ have, need, ...e }) => ({ ...e, complete: e.complete || have.size >= need }));
}

/** the slots for `n` writes of an effect: the ones it already has (a new version takes its place), then empty ones */
export function vfxSlotsFor(s: VfxSlots, block: number, id: number, n: number): number[] {
  const own = s.slots.filter((x) => x.state !== 'empty' && x.id === id && x.block === block);
  const free = [...own, ...s.slots.filter((x) => x.state === 'empty')].slice(0, n).map((x) => x.slot);
  if (free.length < n) throw new Error('the pedal has no free VFX slot left');
  return free;
}
