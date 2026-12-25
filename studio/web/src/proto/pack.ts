// Byte helpers of the formats: what Python's struct, str.encode('latin-1', 'replace') and round() do.

export const latin1 = (b: Uint8Array) => { let s = ''; for (const c of b) s += String.fromCharCode(c); return s; };
/** Python's str.encode('latin-1', 'replace'): what does not fit becomes '?' (one per code point) */
export function toLatin1(s: string): number[] {
  return Array.from(s, (ch) => { const c = ch.codePointAt(0)!; return c < 256 ? c : 0x3f; });
}
/** Python's round(): halves go to the even number */
export function roundEven(x: number): number {
  const f = Math.floor(x), d = x - f;
  return d < 0.5 ? f : d > 0.5 ? f + 1 : f % 2 === 0 ? f : f + 1;
}
export const clamp = (x: number, lo: number, hi: number) => Math.max(lo, Math.min(hi, x));

/** like struct.pack: a field out of its range is an error, not a wrapped number */
export function fit(x: number, lo: number, hi: number, what: string): number {
  if (!Number.isInteger(x) || x < lo || x > hi) throw new RangeError(`${what} ${x} does not fit ${lo}..${hi}`);
  return x;
}

export class Out {
  b: number[] = [];
  u8(x: number) { this.b.push(fit(x, 0, 255, 'u8')); return this; }
  i8(x: number) { this.b.push(fit(x, -128, 127, 'i8') & 255); return this; }
  u16(x: number) { fit(x, 0, 65535, 'u16'); this.b.push(x & 255, x >> 8); return this; }
  f32(x: number) { const v = new DataView(new ArrayBuffer(4)); v.setFloat32(0, x, true); this.b.push(...new Uint8Array(v.buffer)); return this; }
  bytes(a: ArrayLike<number>) { this.b.push(...Array.from(a)); return this; }
  pad(n: number) { for (let i = 0; i < n; i++) this.b.push(0); return this; }
}


const CRC_TABLE = Uint32Array.from({ length: 256 }, (_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c >>> 0; });
/** zlib.crc32 */
export function crc32(data: Uint8Array): number {
  let c = 0xffffffff;
  for (const b of data) c = CRC_TABLE[(c ^ b) & 255] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}
