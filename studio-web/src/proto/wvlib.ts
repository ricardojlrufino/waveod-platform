// waveod's effect library (src/fw/wv_library.h, docs/blocks.md): the blocks built as modules (tools/wvfx.py build) that the pedal
// keeps in its flash. Port of studio/waveod_studio/wvlib.py.
//
//   const lib = Library.parse(image);   // what the pedal has (Pedal.library())
//   lib.add(elf);  lib.remove(0x57090007);
//   const image = lib.pack();           // for Pedal.write_library()
//
// The image is the container of the original's effect library with "WVLB" and a CRC-32 of everything after the header; each entry
// has the block's name, menu and parameters (read from the module's descriptor when it is added) and the module ELF.
import { crc32, latin1 } from './pack.ts';

export const MAGIC = [0x57, 0x56, 0x4c, 0x42];       // "WVLB"
export const WVFX_MAGIC = 0x58465657, WVFX_ABI = 1;
export const MENUS = 16, NO_STRING = 0xffff;
export const P_OPTIONS = 0x40, P_UNIT = 0x80;
export const MENU_TAGS = ['DYN', 'FX', 'WAH', 'DRV', 'AMP', 'CAB', 'IR', 'EQ', 'MOD', 'DLY', 'RVB', 'CLN', 'LOOP', 'SND', 'RTN', 'VOL'];

export class LibraryError extends Error {}

export interface ModParam {
  name: string | null; min: number; max: number; step: number; default: number; knob: number; format: number; sync: number;
  options: string[] | null; unit: string | null;
}
export interface Module {
  id: number; menu: number; name: string | null; category: string; flags: number; params: ModParam[]; state: number; buffer: number; elf: Uint8Array;
}

const hex = (n: number) => '0x' + n.toString(16);

/** the block's descriptor read from a module ELF (tools/wvfx.py build): a Module. A file cut short is just as unusable as one that is
    not a block: LibraryError, so every caller shows it instead of crashing */
export function describe(elf: Uint8Array): Module {
  try {
    return describeElf(elf);
  } catch (e) {
    if (e instanceof LibraryError) throw e;
    throw new LibraryError('that is not a block of waveod');
  }
}

function indexOf0(b: Uint8Array, from: number, pair = false): number {
  for (let i = from; i < b.length; i++) if (b[i] === 0 && (!pair || b[i + 1] === 0)) return i;
  throw new RangeError('no terminator');
}

function describeElf(raw: Uint8Array): Module {
  const elf = Uint8Array.from(raw);
  if (elf[0] !== 0x7f || elf[1] !== 0x45 || elf[2] !== 0x4c || elf[3] !== 0x46) throw new LibraryError('that is not an ELF file');
  const v = new DataView(elf.buffer);
  const shoff = v.getUint32(32, true), shnum = v.getUint16(48, true), shstrndx = v.getUint16(50, true);
  const secs = Array.from({ length: shnum }, (_, i) => Array.from({ length: 10 }, (_, k) => v.getUint32(shoff + 40 * i + 4 * k, true)));
  const so = secs[shstrndx][4];
  const names = secs.map((s) => latin1(elf.subarray(so + s[0], indexOf0(elf, so + s[0]))));
  const regions = new Map<number, Uint8Array>();
  ['ER_IROM', 'ER_SROM', 'ER_IRAM', 'ER_SRAM'].forEach((n, r) => {
    const at = names.indexOf(n);
    if (at >= 0) {
      const s = secs[at];
      regions.set(r, s[1] !== 8 ? elf.slice(s[4], s[4] + s[5]) : new Uint8Array(s[5]));
    }
  });
  const relocated = new Map<number, number>();
  const ri = names.indexOf('.rel.dyn'), si = names.indexOf('.symtab');
  if (ri >= 0 && si >= 0) {
    const s = secs[ri], st = secs[si];
    for (let j = 0; j < s[5] >> 3; j++) {
      const P = v.getUint32(s[4] + 8 * j, true), info = v.getUint32(s[4] + 8 * j + 4, true);
      relocated.set(P, v.getUint32(st[4] + 16 * (info >>> 8) + 4, true) >>> 28);
    }
  }
  const word = (addr: number): number => {
    const d = regions.get(addr >>> 28);
    if (!d || (addr & 0x0fffffff) + 4 > d.length) throw new LibraryError(`address ${hex(addr)} is outside the module`);
    return new DataView(d.buffer, d.byteOffset, d.byteLength).getUint32(addr & 0x0fffffff, true);
  };
  const pointer = (addr: number): number => {
    const w = word(addr);
    if (!relocated.has(addr)) {
      if (w) throw new LibraryError(`the pointer at ${hex(addr)} has no relocation`);
      return 0;
    }
    return (((relocated.get(addr)! << 28) | w) >>> 0);
  };
  const region = (addr: number) => { const d = regions.get(addr >>> 28); if (!d) throw new RangeError('no region'); return d; };
  const string = (addr: number): string | null => {
    if (!addr) return null;
    const d = region(addr), o = addr & 0x0fffffff;
    return latin1(d.subarray(o, indexOf0(d, o)));
  };
  const packed = (addr: number): string[] | null => {
    if (!addr) return null;
    const d = region(addr), o = addr & 0x0fffffff;
    return latin1(d.subarray(o, indexOf0(d, o, true) + 1)).split('\0').slice(0, -1);
  };

  if (!regions.has(0) || word(4) !== WVFX_MAGIC) throw new LibraryError('that is not a block of waveod');
  const da = pointer(12);
  if (word(da) !== WVFX_MAGIC || word(da + 4) !== WVFX_ABI) throw new LibraryError(`the module's ABI is ${word(da + 4)}`);
  const d = region(da), o = (da & 0x0fffffff) + 12;
  const menu = d[o], nparams = d[o + 1], flags = d[o + 2];
  const params: ModParam[] = [];
  const pa = pointer(da + 24);
  for (let k = 0; k < nparams; k++) {
    const p = pa + 32 * k;
    const rd = region(p), ro = p & 0x0fffffff;
    const dv = new DataView(rd.buffer, rd.byteOffset, rd.byteLength);
    params.push({ name: string(pointer(p)), min: dv.getFloat32(ro + 4, true), max: dv.getFloat32(ro + 8, true), step: dv.getFloat32(ro + 12, true),
                  default: dv.getFloat32(ro + 16, true), knob: rd[ro + 20], format: rd[ro + 21], sync: rd[ro + 22],
                  options: packed(pointer(p + 24)), unit: string(pointer(p + 28)) });
  }
  return { id: word(da + 8), menu, flags, name: string(pointer(da + 16)), category: string(pointer(da + 20)) || '', params, state: word(da + 28),
           buffer: word(da + 32), elf };
}

const same = (a: Uint8Array | number[], b: Uint8Array | number[]) => a.length === b.length && a.every((x, i) => x === b[i]);

export class Library {
  modules: Module[];
  constructor(modules: Module[] = []) { this.modules = modules.slice(); }
  get length() { return this.modules.length; }
  [Symbol.iterator]() { return this.modules[Symbol.iterator](); }
  find(id: number) { return this.modules.find((m) => m.id === id) ?? null; }

  /** a module ELF into the library (one with the same id is replaced); its Module */
  add(elf: Uint8Array, id?: number, name?: string): Module {
    const m = describe(elf);
    if (id !== undefined) m.id = id;
    if (name !== undefined) m.name = name;
    if (m.id >>> 24 !== 0x57 || ((m.id >>> 16) & 0xff) !== m.menu || m.menu >= MENUS) throw new LibraryError(`the identifier ${hex(m.id)} does not belong to menu ${m.menu}`);
    this.modules = [...this.modules.filter((x) => x.id !== m.id), m];
    return m;
  }

  remove(id: number) { this.modules = this.modules.filter((x) => x.id !== id); }

  pack(): Uint8Array {
    const blobs: number[][] = [], byMenu: number[][] = Array.from({ length: MENUS }, () => []);
    const u16 = (b: number[], x: number) => b.push(x & 255, (x >> 8) & 255);
    const u32 = (b: number[], x: number) => b.push(x & 255, (x >>> 8) & 255, (x >>> 16) & 255, (x >>> 24) & 255);
    const f32 = (b: number[], x: number) => { const dv = new DataView(new ArrayBuffer(4)); dv.setFloat32(0, x, true); b.push(...new Uint8Array(dv.buffer)); };
    const enc = (t: string) => Array.from(t, (ch) => ch.codePointAt(0)! & 255);       // latin-1 (what is not it is the caller's to avoid)
    for (const m of this.modules) {
      const strings: number[] = [];
      const s = (text: string | null | undefined): number => {
        if (text === null || text === undefined) return NO_STRING;
        const o = strings.length;
        strings.push(...enc(text), 0);
        return o;
      };
      const name = s(m.name), cat = s(m.category || '');
      const recs: number[] = [];
      for (const p of m.params) {
        let extra = NO_STRING, f1 = 0;
        if (p.options && p.options.length) {
          extra = strings.length; f1 = P_OPTIONS;
          for (const x of p.options) strings.push(...enc(x), 0);
          strings.push(0);
        } else if (p.unit) {
          extra = s(p.unit); f1 = P_UNIT;
        }
        u16(recs, extra); u16(recs, s(p.name));
        f32(recs, p.min); f32(recs, p.max); f32(recs, p.step); f32(recs, p.default);
        recs.push(p.knob, f1, p.sync, p.format || 0xff);
      }
      const hdr: number[] = [];
      u32(hdr, 0); u32(hdr, 0); u32(hdr, m.id); u32(hdr, 0xffffffff);
      hdr.push(m.params.length, 0, m.flags, 0);
      u16(hdr, name); u16(hdr, cat);
      hdr.push(...recs, ...strings);
      while (hdr.length % 8) hdr.push(0xff);
      const blob = [...hdr, ...m.elf];
      while (blob.length % 8) blob.push(0xff);
      const total = hdr.length + m.elf.length;
      blob.splice(0, 8, total & 255, (total >>> 8) & 255, (total >>> 16) & 255, (total >>> 24) & 255,
                  hdr.length & 255, (hdr.length >>> 8) & 255, (hdr.length >>> 16) & 255, (hdr.length >>> 24) & 255);
      byMenu[m.menu].push(blobs.length);
      blobs.push(blob);
    }
    const head = 0x18 + 4 * MENUS;
    const lists: number[] = [];
    let at = head;
    for (let m = 0; m < MENUS; m++) { lists.push(at); at += 4 + 4 * byMenu[m].length; }
    const indexSize = (at + 7) & ~7;
    const offsets: number[] = [];
    at = indexSize;
    for (const b of blobs) { offsets.push(at); at += b.length; }
    const img: number[] = [...MAGIC];
    for (const x of [head, indexSize, at, 0, MENUS]) u32(img, x);
    for (const x of lists) u32(img, x);
    for (let m = 0; m < MENUS; m++) { u32(img, byMenu[m].length); for (const i of byMenu[m]) u32(img, offsets[i]); }
    while (img.length < indexSize) img.push(0xff);
    for (const b of blobs) img.push(...b);
    const out = Uint8Array.from(img);
    const crc = crc32(out.subarray(0x18));
    new DataView(out.buffer).setUint32(0x10, crc, true);
    return out;
  }

  /** the library in `img` (empty = an empty library; anything else invalid: LibraryError) */
  static parse(img: Uint8Array): Library {
    const lib = new Library();
    if (!img.length) return lib;
    if (img.length < 0x18 || !same(img.subarray(0, 4), MAGIC)) throw new LibraryError('that is not a library image');
    const v = new DataView(img.buffer, img.byteOffset, img.byteLength);
    const total = v.getUint32(12, true), crc = v.getUint32(16, true), menus = v.getUint32(20, true);
    if (total > img.length || crc32(img.subarray(0x18, total)) !== crc) throw new LibraryError('the library image fails its CRC');
    for (let menu = 0; menu < menus; menu++) {
      const lst = v.getUint32(0x18 + 4 * menu, true);
      const n = v.getUint32(lst, true);
      for (let i = 0; i < n; i++) {
        const off = v.getUint32(lst + 4 + 4 * i, true);
        const size = v.getUint32(off, true), hdr = v.getUint32(off + 4, true), id = v.getUint32(off + 8, true);
        const nparams = img[off + 16], flags = img[off + 18];
        const nameAt = v.getUint16(off + 20, true), catAt = v.getUint16(off + 22, true);
        const strings = off + 24 + 24 * nparams;
        const s = (at: number) => (at === NO_STRING ? null : latin1(img.subarray(strings + at, indexOf0(img, strings + at))));
        const params: ModParam[] = [];
        for (let k = 0; k < nparams; k++) {
          const p = off + 24 + 24 * k;
          const extra = v.getUint16(p, true), nm = v.getUint16(p + 2, true);
          const knob = img[p + 20], f1 = img[p + 21], sync = img[p + 22], fmt = img[p + 23];
          let options: string[] | null = null, unit: string | null = null;
          if (extra !== NO_STRING && f1 & P_OPTIONS) {
            const o = strings + extra;
            options = latin1(img.subarray(o, indexOf0(img, o, true) + 1)).split('\0').slice(0, -1);
          } else if (extra !== NO_STRING && f1 & P_UNIT) {
            unit = s(extra);
          }
          params.push({ name: s(nm), min: v.getFloat32(p + 4, true), max: v.getFloat32(p + 8, true), step: v.getFloat32(p + 12, true),
                        default: v.getFloat32(p + 16, true), knob, format: fmt === 0xff ? 0 : fmt, sync, options, unit });
        }
        const elf = img.slice(off + hdr, off + size);
        const own = describe(elf);
        lib.modules.push({ id, menu, flags, name: s(nameAt), category: s(catAt) || '', params, state: own.state, buffer: own.buffer, elf });
      }
    }
    return lib;
  }
}
