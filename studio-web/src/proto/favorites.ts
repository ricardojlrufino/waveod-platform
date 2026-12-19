// waveod's favorites (src/fw/wv_favorite.h): a block saved by name, its model and knob values. The pedal keeps them (protocol 17);
// here their record format and the .wvfav files. Port of studio/waveod_studio/favorites.py.
//
// Record: "WF" u8 version u8 flags, then chunks {u8 tag, u16 length, bytes}: 1 NAME, 2 MODEL (i8 menu, i16 index, u32 id),
// 3 KNOBS (u8 n <= 32, f32 knob[n]), 4 NAMES (n x {u8 length, bytes}: the parameter on each knob word).
//
// A .wvfav file is JSON: {"format": "waveod-favorites", "version": 1, "favorites": [favorite, ...]}, a favorite being
// {"name", "default", "menu", "index", "id", "knobs": [{"value", "param"}, ...]} (param "" = no parameter there).
import { Out } from './pack.ts';

export const VERSION = 1, NAME_LEN = 16, KNOBS = 32, PNAME_LEN = 15, DEFAULT = 0x01;
export const TAG_NAME = 1, TAG_MODEL = 2, TAG_KNOBS = 3, TAG_NAMES = 4;
export const FILE_FORMAT = 'waveod-favorites', FILE_VERSION = 1, EXT = '.wvfav';

export class FavoriteError extends Error {}

export interface FavoriteKnob { value: number; param: string }
export interface Favorite { name: string; default: boolean; menu: number; index: number; id: number; knobs: FavoriteKnob[] }

const enc = new TextEncoder();
const dec = new TextDecoder('utf-8');

/** at most n bytes of UTF-8, not cutting a character */
function cut(text: string, n: number): Uint8Array {
  const b = enc.encode(text);
  if (b.length <= n) return b;
  let end = n;
  while (end > 0 && (b[end] & 0xc0) === 0x80) end--;          // b[end] is inside a character: back to where it starts
  return b.subarray(0, end);
}

/** a favorite (as decode gives) into its record */
export function encode(f: { name: string; menu: number; id: number; index?: number; default?: boolean; knobs?: { value: number; param?: string }[] }): Uint8Array {
  const name = cut(f.name.trim(), NAME_LEN);
  const knobs = (f.knobs ?? []).slice(0, KNOBS);
  if (!name.length || f.menu < 0) throw new FavoriteError('a favorite needs a name and a model');
  const chunk = (tag: number, body: ArrayLike<number>) => new Out().u8(tag).u16(body.length).bytes(body).b;
  const model = new Out().i8(f.menu);
  const idx = f.index ?? 0;
  if (!Number.isInteger(idx) || idx < -32768 || idx > 32767) throw new RangeError(`index ${idx} does not fit`);
  model.b.push(idx & 255, (idx >> 8) & 255);
  if (!Number.isInteger(f.id) || f.id < 0 || f.id > 0xffffffff) throw new RangeError(`id ${f.id} does not fit`);
  model.b.push(f.id & 255, (f.id >>> 8) & 255, (f.id >>> 16) & 255, (f.id >>> 24) & 255);
  const kb = new Out().u8(knobs.length);
  for (const k of knobs) kb.f32(k.value);
  const nb = new Out();
  for (const k of knobs) { const p = cut(k.param ?? '', PNAME_LEN); nb.u8(p.length).bytes(p); }
  const out = new Out().bytes([0x57, 0x46, VERSION, f.default ? DEFAULT : 0]);
  out.bytes(chunk(TAG_NAME, name)).bytes(chunk(TAG_MODEL, model.b)).bytes(chunk(TAG_KNOBS, kb.b)).bytes(chunk(TAG_NAMES, nb.b));
  return Uint8Array.from(out.b);
}

/** a record into a favorite; FavoriteError when it is not one */
export function decode(rec: Uint8Array): Favorite {
  if (rec.length < 4 || rec[0] !== 0x57 || rec[1] !== 0x46 || rec[2] !== VERSION) throw new FavoriteError('not a favorite');
  const v = new DataView(rec.buffer, rec.byteOffset, rec.byteLength);
  const f: Favorite = { name: '', default: !!(rec[3] & DEFAULT), menu: -1, index: 0, id: 0, knobs: [] };
  const names: string[] = [];
  let at = 4;
  while (at + 3 <= rec.length) {
    const tag = rec[at], n = v.getUint16(at + 1, true);
    if (at + 3 + n > rec.length) break;
    const body = rec.subarray(at + 3, at + 3 + n);
    const bv = new DataView(body.buffer, body.byteOffset, body.byteLength);
    at += 3 + n;
    if (tag === TAG_NAME && n > 0 && n <= NAME_LEN) {
      f.name = dec.decode(body);
    } else if (tag === TAG_MODEL && n >= 7) {
      f.menu = bv.getInt8(0);
      f.index = bv.getInt16(1, true);
      f.id = bv.getUint32(3, true);
    } else if (tag === TAG_KNOBS && n >= 1 && body[0] <= KNOBS && n >= 1 + 4 * body[0]) {
      f.knobs = Array.from({ length: body[0] }, (_, i) => ({ value: bv.getFloat32(1 + 4 * i, true), param: '' }));
    } else if (tag === TAG_NAMES) {
      for (let p = 0; p < n && names.length < KNOBS; ) {
        const k = body[p];
        names.push(dec.decode(body.subarray(p + 1, p + 1 + k).subarray(0, PNAME_LEN)));
        p += 1 + k;
      }
    }
  }
  if (!f.name || f.menu < 0) throw new FavoriteError('not a favorite');
  f.knobs.forEach((k, i) => { if (i < names.length) k.param = names[i]; });
  return f;
}

/** favorites as a .wvfav file */
export function file_bytes(favorites: Favorite[]): Uint8Array {
  const doc = {
    format: FILE_FORMAT, version: FILE_VERSION,
    favorites: favorites.map((f) => ({ name: f.name, default: !!f.default, menu: f.menu, index: f.index ?? 0, id: f.id,
                                       knobs: f.knobs.map((k) => ({ value: k.value, param: k.param ?? '' })) })),
  };
  return enc.encode(JSON.stringify(doc, null, 1));
}

const num = (x: unknown): number => {
  if (typeof x === 'number' && Number.isFinite(x)) return x;
  if (typeof x === 'boolean') return x ? 1 : 0;
  if (typeof x === 'string' && x.trim() !== '' && Number.isFinite(Number(x))) return Number(x);
  throw new TypeError('not a number');
};
/** Python's int(): a whole number, or a string of digits; a fraction is cut */
const int = (x: unknown): number => {
  if (typeof x === 'string' && !/^\s*[+-]?\d+\s*$/.test(x)) throw new TypeError('not an integer');
  return Math.trunc(num(x));
};

const need = (o: any, k: string) => { if (o === null || typeof o !== 'object' || !(k in o)) throw new TypeError(k); return o[k]; };
const iter = (x: unknown): unknown[] => { if (!Array.isArray(x)) throw new TypeError('not a list'); return x; };
/** Python's str() of what a JSON file can hold */
const pystr = (x: unknown) => (x === null ? 'None' : x === true ? 'True' : x === false ? 'False' : String(x));

/** the favorites of a .wvfav file (each checked by encoding it) */
export function read_file(data: Uint8Array): Favorite[] {
  let doc: any;
  try {
    doc = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(data));
  } catch {
    throw new FavoriteError('not a favorites file');
  }
  if (!doc || typeof doc !== 'object' || Array.isArray(doc) || doc.format !== FILE_FORMAT || doc.version !== FILE_VERSION) {
    throw new FavoriteError('not a favorites file');
  }
  const out: Favorite[] = [];
  for (const f of doc.favorites || []) {
    try {
      const g: Favorite = {
        name: pystr(need(f, 'name')), default: !!f.default, menu: int(need(f, 'menu')),
        index: int(f.index === undefined ? 0 : f.index), id: int(need(f, 'id')) >>> 0,
        knobs: (f.knobs === undefined ? [] : iter(f.knobs)).map((k: any) => ({ value: num(need(k, 'value')), param: pystr(k.param === undefined ? '' : k.param) })),
      };
      encode(g);
      out.push(g);
    } catch {
      throw new FavoriteError('a favorite in the file is damaged');
    }
  }
  return out;
}
