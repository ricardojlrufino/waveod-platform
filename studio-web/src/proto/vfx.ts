// The VFX effects of the GP-150's engine (the pedal and the box), in group 0xF: the messages of engine/gp150/box_msgs.h. The container
// and its parts are the VFX specification's (vfx-guitar-plugin-spec); here are only the answers that list and install them.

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
