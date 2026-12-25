// LZO1X, the compression of the editor protocol's payloads (port of studio/waveod_studio/usb/htmidi.py).
// Sending stores the data as literal runs (no compression, a valid stream); receiving decodes the full format.

/** a valid LZO1X stream holding `data` as literal runs only */
export function lzoStore(data: Uint8Array): Uint8Array {
  const n = data.length;
  const end = [0x11, 0, 0];
  let head: number[];
  if (n === 0) return Uint8Array.from(end);
  if (n <= 238) {
    head = [n + 17];
  } else {
    let k = Math.floor((n - 18) / 255), r = (n - 18) % 255;
    if (r === 0) { k -= 1; r = 255; }
    head = [0, ...new Array<number>(k).fill(0), r];
  }
  const out = new Uint8Array(head.length + n + 3);
  out.set(head, 0);
  out.set(data, head.length);
  out.set(end, head.length + n);
  return out;
}

export class LzoError extends Error {}

export function lzoDecompress(src: Uint8Array): Uint8Array {
  let out = new Uint8Array(Math.max(256, src.length * 4));
  let o = 0, ip = 0, t = 0;
  const byte = (i: number): number => {
    if (i >= src.length) throw new LzoError('LZO input ends too soon');
    return src[i];
  };
  const room = (n: number) => {
    if (o + n > out.length) {
      const bigger = new Uint8Array(Math.max(out.length * 2, o + n));
      bigger.set(out.subarray(0, o));
      out = bigger;
    }
  };
  const literals = (n: number) => {
    if (ip + n > src.length) throw new LzoError('LZO input ends too soon');
    room(n);
    out.set(src.subarray(ip, ip + n), o);
    o += n; ip += n;
  };
  const copyMatch = (pos: number, n: number) => {
    if (pos < 0 || pos >= o) throw new LzoError('LZO match before the start');
    room(n);
    for (let i = 0; i < n; i++) out[o + i] = out[pos + i];     // may overlap: byte by byte
    o += n;
  };
  const ext = (base: number): number => {
    let v = 0;
    while (byte(ip) === 0) { v += 255; ip++; }
    v += base + byte(ip);
    ip++;
    return v;
  };

  type State = 'start' | 'loop' | 'first' | 'match' | 'done' | 'next';
  let state: State = 'start';
  for (;;) {
    switch (state) {
      case 'start':
        if (byte(0) > 17) {
          t = src[0] - 17;
          ip = 1;
          literals(t);
          state = t >= 4 ? 'first' : 'next';
        } else {
          state = 'loop';
        }
        break;
      case 'loop':
        t = byte(ip++);
        if (t >= 16) { state = 'match'; break; }
        if (t === 0) t = ext(15);
        literals(t + 3);
        state = 'first';
        break;
      case 'first': {
        t = byte(ip++);
        if (t >= 16) { state = 'match'; break; }
        const pos = o - (1 + 0x0800) - (t >> 2) - (byte(ip++) << 2);
        copyMatch(pos, 3);
        state = 'done';
        break;
      }
      case 'match':
        if (t >= 64) {
          const pos = o - 1 - ((t >> 2) & 7) - (byte(ip++) << 3);
          copyMatch(pos, (t >> 5) - 1 + 2);
        } else if (t >= 32) {
          t &= 31;
          if (t === 0) t = ext(31);
          const pos = o - 1 - ((byte(ip) | byte(ip + 1) << 8) >> 2);
          ip += 2;
          copyMatch(pos, t + 2);
        } else if (t >= 16) {
          let pos = o - ((t & 8) << 11);
          t &= 7;
          if (t === 0) t = ext(7);
          pos -= (byte(ip) | byte(ip + 1) << 8) >> 2;
          ip += 2;
          if (pos === o) return out.slice(0, o);
          pos -= 0x4000;
          copyMatch(pos, t + 2);
        } else {
          const pos = o - 1 - (t >> 2) - (byte(ip++) << 2);
          copyMatch(pos, 2);
        }
        state = 'done';
        break;
      case 'done':
        t = byte(ip - 2) & 3;
        if (t === 0) { state = 'loop'; break; }
        literals(t);
        state = 'next';
        break;
      case 'next':
        t = byte(ip++);
        state = 'match';
        break;
    }
  }
}
