// Little-endian fields and {u8 n, bytes} texts of an answer, and the byte builders of a request (struct.pack's '<' formats).

const utf8 = new TextDecoder('utf-8');

/** the bytes as Latin-1 (every byte one character; TextDecoder's 'latin1' is windows-1252, not this) */
export function latin1(b: Uint8Array): string {
  let s = '';
  for (const c of b) s += String.fromCharCode(c);
  return s;
}

/** up to the first 0 */
export function cstring(b: Uint8Array): string {
  const z = b.indexOf(0);
  return latin1(z < 0 ? b : b.subarray(0, z));
}

export class Reader {
  private v: DataView;
  at = 0;
  readonly d: Uint8Array;
  constructor(d: Uint8Array) { this.d = d; this.v = new DataView(d.buffer, d.byteOffset, d.byteLength); }

  private need(n: number) {
    if (this.at + n > this.d.length) throw new RangeError(`the answer ends too soon (${this.at + n} > ${this.d.length})`);
  }
  u8() { this.need(1); return this.v.getUint8(this.at++); }
  i8() { this.need(1); return this.v.getInt8(this.at++); }
  u16() { this.need(2); const x = this.v.getUint16(this.at, true); this.at += 2; return x; }
  i16() { this.need(2); const x = this.v.getInt16(this.at, true); this.at += 2; return x; }
  u32() { this.need(4); const x = this.v.getUint32(this.at, true); this.at += 4; return x; }
  i32() { this.need(4); const x = this.v.getInt32(this.at, true); this.at += 4; return x; }
  f32() { this.need(4); const x = this.v.getFloat32(this.at, true); this.at += 4; return x; }
  bytes(n: number) { this.need(n); const x = this.d.subarray(this.at, this.at + n); this.at += n; return x; }
  text() { const n = this.u8(); return utf8.decode(this.bytes(Math.min(n, this.left()))); }
  left() { return this.d.length - this.at; }
}

/** a request's body: fields in little-endian order */
export class Builder {
  private parts: number[] = [];
  private put(n: number, f: (v: DataView) => void) {
    const b = new Uint8Array(n);
    f(new DataView(b.buffer));
    this.parts.push(...b);
    return this;
  }
  u8(x: number) { this.parts.push(x & 255); return this; }
  u16(x: number) { return this.put(2, (v) => v.setUint16(0, x, true)); }
  u32(x: number) { return this.put(4, (v) => v.setUint32(0, x >>> 0, true)); }
  i32(x: number) { return this.put(4, (v) => v.setInt32(0, x, true)); }
  f32(x: number) { return this.put(4, (v) => v.setFloat32(0, x, true)); }
  bytes(b: Uint8Array) { this.parts.push(...b); return this; }
  done() { return Uint8Array.from(this.parts); }
}
