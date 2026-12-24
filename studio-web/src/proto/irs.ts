// User IRs and the Clone slots as the pedal keeps them in its flash (src/fw/ir_store.c, ir_fs.c): port of the file-system readers of
// studio/waveod_studio/irs.py. A slot holds 1024 samples at 44.1 kHz as int32 with 24-bit values, 4096 bytes. waveod reads the flash for
// the PC, so what a slot really holds comes back from the pedal. (The WAV conversion and the NAM packing are not here yet.)
import { latin1 } from './pack.ts';

export const RATE = 44100, SAMPLES = 1024, DATA_SIZE = SAMPLES * 4;
/** waveod-desktop at 48 kHz holds the GP-150's: 2048 samples, two sectors a slot (src/fw/ir_store.h) */
export const RATE_48 = 48000, SAMPLES_48 = 2048, DATA_SIZE_48 = SAMPLES_48 * 4;
export const SLOTS = 20, NAME_MAX = 16;
export const FULL = 1 << 23;
export const FS_BASE = 0x753000, FS_SIZE = 0x2d000, FS_MAGIC = 0x5afa;
export const CLONE_FS_BASE = 0x40a000, CLONE_FS_SIZE = 0x36000, CLONE_SLOTS = 20, CLONE_DATA = 0x2000;

export interface FsSlot { name: string; data: Uint8Array }
export type Read = (offset: number, n: number) => Promise<Uint8Array> | Uint8Array;

/** 1024 (or, at 48 kHz, 2048) floats -> the slot's bytes (int32, 24-bit values) */
export function pack(samples: ArrayLike<number>): Uint8Array {
  const n = samples.length === SAMPLES_48 ? SAMPLES_48 : SAMPLES;
  const out = new Uint8Array(n * 4), v = new DataView(out.buffer);
  for (let i = 0; i < n; i++) {
    const x = Math.max(-FULL, Math.min(FULL - 1, pyRound(samples[i] * FULL)));
    v.setInt32(4 * i, x, true);
  }
  return out;
}

export function unpack(data: Uint8Array): number[] {
  const v = new DataView(data.buffer, data.byteOffset, data.byteLength);
  return Array.from({ length: data.byteLength / 4 }, (_, i) => v.getInt32(4 * i, true) / FULL);
}

/** Python's round(): halves go to the even number */
function pyRound(x: number): number {
  const f = Math.floor(x), d = x - f;
  return d < 0.5 ? f : d > 0.5 ? f + 1 : f % 2 === 0 ? f : f + 1;
}

/** an entry's name: up to the first 0, then up to the first 0xFF */
function entryName(area: Uint8Array, at: number): string {
  let b = area.subarray(at, at + 17);
  const z = b.indexOf(0);
  if (z >= 0) b = b.subarray(0, z);
  const f = b.indexOf(0xff);
  if (f >= 0) b = b.subarray(0, f);
  return latin1(b);
}

/** the user IR file system -> a FsSlot or null per slot, read the way the firmware reads it: three directory sectors, entries marked
    'Z' with the data block at u16 @2 and the name at 8. read(offset, n) gives bytes of the area (offsets from FS_BASE): only the
    directory sectors and the slots' blocks are read */
export async function user_slots(read: Read): Promise<(FsSlot | null)[]> {
  const out: (FsSlot | null)[] = new Array(SLOTS).fill(null);
  const head = await read(0, 0x10);
  const hv = new DataView(head.buffer, head.byteOffset, head.byteLength);
  if (head.length < 0x10 || hv.getUint16(0, true) >> 7 !== FS_MAGIC >> 7) return out;
  const sector = hv.getUint16(4, true), esize = head[0x0d], cap = head[0x0c];
  const size = hv.getUint16(8, true) === DATA_SIZE_48 ? DATA_SIZE_48 : DATA_SIZE;
  if (!sector || sector * 3 > FS_SIZE || !esize || ((sector - 0x10) / esize | 0) === 0) return out;
  const per = ((sector - 0x10) / esize) | 0;
  const area = await read(0, 3 * sector);
  const av = new DataView(area.buffer, area.byteOffset, area.byteLength);
  const dirs = new Map<number, number>();
  for (let s = 0; s < 3; s++) {
    const h = s * sector;
    if (av.getUint16(h, true) === FS_MAGIC) dirs.set(area[h + 0x0b], h);      // the last sector with that index wins, as in ir_store.c
  }
  for (let n = 0; n < Math.min(cap, SLOTS); n++) {
    const h = dirs.get(Math.floor(n / per));
    if (h === undefined) continue;
    const e = h + 0x10 + (n % per) * esize;
    if (e + esize > area.length || area[e] !== 0x5a) continue;
    const block = av.getUint16(e + 2, true);
    const off = size > sector && block >= 3 ? sector * 3 + size * (block - 3) : sector * block;
    if (!block || off + size > FS_SIZE) continue;
    out[n] = { name: entryName(area, e + 8), data: Uint8Array.from(await read(off, size)) };
  }
  return out;
}

/** the Clone file system -> {slot: FsSlot or null} for the slots in `wanted` (default: all 20). A slot of the original's 10 without an
    entry plays the factory capture of the IR directory, which this does not read (null). read(offset, n) gives bytes of the area (offsets
    from CLONE_FS_BASE) */
export async function clone_slots(read: Read, wanted?: number[]): Promise<Record<number, FsSlot | null>> {
  const list = wanted ?? Array.from({ length: CLONE_SLOTS }, (_, i) => i);
  const out: Record<number, FsSlot | null> = {};
  for (const n of list) out[n] = null;
  const head = await read(0, 0x10);
  const hv = new DataView(head.buffer, head.byteOffset, head.byteLength);
  if (head.length < 0x10 || hv.getUint16(0, true) >> 7 !== FS_MAGIC >> 7) return out;
  const sector = hv.getUint16(4, true), blockSize = hv.getUint16(0x0a, true), esize = head[0x08];
  if (!sector || sector > 0x10000 || !esize || ((sector - 0x10) / esize | 0) === 0) return out;
  const per = ((sector - 0x10) / esize) | 0;
  const area = await read(0, 3 * sector);
  const av = new DataView(area.buffer, area.byteOffset, area.byteLength);
  const dirs = new Map<number, number>();
  for (let s = 0; s < 3; s++) {
    const h = s * sector;
    if (av.getUint16(h, true) === FS_MAGIC) dirs.set(area[h + 0x07], h);
  }
  for (const n of list) {
    const h = n >= 0 && n < CLONE_SLOTS ? dirs.get(Math.floor(n / per)) : undefined;
    if (h === undefined) continue;
    const e = h + 0x10 + (n % per) * esize;
    if (e + esize > area.length || area[e] !== 0x5a) continue;
    const off = blockSize * av.getUint16(e + 2, true) + 3 * sector;
    if (off + CLONE_DATA > CLONE_FS_SIZE) continue;
    out[n] = { name: entryName(area, e + 8), data: Uint8Array.from(await read(off, CLONE_DATA)) };
  }
  return out;
}
