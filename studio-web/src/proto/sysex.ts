// The editor protocol's link layer on SysEx (port of studio/waveod_studio/usb/htmidi.py; the firmware side is src/editor/link.c):
//   message  u32 cmd | u32 n | n bytes of LZO1X data; a request (flag 0x11) has n = 0
//   packet   F0 21 25 4D 50 00 00 cs flag len_lo len_hi off_lo off_hi <2 nibbles per byte> F7
//            len = the message's length (14 bits), off = this chunk's offset, cs = sum of the nibbles & 0x7F
import { lzoDecompress, lzoStore } from './lzo.ts';

export const HDR = Uint8Array.of(0x21, 0x25, 0x4d, 0x50, 0x00, 0x00);
export const CHUNK = 0xb8;
export const FLAG_REQ = 0x11, FLAG_DATA = 0x12, FLAG_NAK = 0x13;
export const MAX_MESSAGE = (1 << 14) - 1;

export function message(cmd: number, payload?: Uint8Array): Uint8Array {
  const z = payload && payload.length ? lzoStore(payload) : new Uint8Array(0);
  const out = new Uint8Array(8 + z.length);
  const v = new DataView(out.buffer);
  v.setUint32(0, cmd >>> 0, true);
  v.setUint32(4, z.length, true);
  out.set(z, 8);
  return out;
}

export function packets(msg: Uint8Array, flag = FLAG_DATA): Uint8Array[] {
  const total = msg.length;
  if (total >= 1 << 14) throw new RangeError(`message of ${total} bytes does not fit the 14-bit length field`);
  const out: Uint8Array[] = [];
  for (let off = 0; off < total; off += CHUNK) {
    const part = msg.subarray(off, Math.min(off + CHUNK, total));
    const p = new Uint8Array(1 + HDR.length + 6 + 2 * part.length + 1);
    let cs = 0, at = 1 + HDR.length + 6;
    for (const b of part) {
      p[at++] = b >> 4;
      p[at++] = b & 15;
      cs += (b >> 4) + (b & 15);
    }
    p[0] = 0xf0;
    p.set(HDR, 1);
    p.set([cs & 0x7f, flag, total & 0x7f, total >> 7, off & 0x7f, off >> 7], 1 + HDR.length);
    p[p.length - 1] = 0xf7;
    out.push(p);
  }
  return out;
}

export type Received =
  | { flag: typeof FLAG_NAK; offset: number }
  | { flag: number; cmd: number; payload: Uint8Array };

/** feed the packets from the pedal; a message comes out when its last chunk is in */
export class Reassembler {
  private buf = new Uint8Array(0);
  private total = 0;
  private got = 0;

  feed(p: Uint8Array): Received | null {
    if (p.length < 14 || p[0] !== 0xf0 || p[p.length - 1] !== 0xf7 || p[3] !== 0x4d || p[4] !== 0x50) return null;
    const flag = p[8];
    const total = p[9] | (p[10] << 7);
    const off = p[11] | (p[12] << 7);
    const nib = p.subarray(13, p.length - 1);
    const n = nib.length >> 1;
    if (flag === FLAG_NAK) return { flag, offset: off };
    if (off === 0) {
      this.buf = new Uint8Array(total);
      this.total = total;
      this.got = 0;
    }
    if (off !== this.got || off + n > this.total) {
      this.got = -1;
      return null;
    }
    for (let i = 0; i < n; i++) this.buf[off + i] = (nib[2 * i] << 4) | nib[2 * i + 1];
    this.got += n;
    if (this.got !== this.total || this.total < 8) return null;
    const v = new DataView(this.buf.buffer, this.buf.byteOffset, this.buf.byteLength);
    const cmd = v.getUint32(0, true), len = v.getUint32(4, true);
    const body = this.buf.slice(8, 8 + len);
    if (!len) return { flag, cmd, payload: new Uint8Array(0) };
    try {
      return { flag, cmd, payload: lzoDecompress(body) };
    } catch {                                           // not every reply path compresses
      return { flag, cmd, payload: body };
    }
  }
}
