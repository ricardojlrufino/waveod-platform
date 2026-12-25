/*
 * The files a page reads into what the slots hold, as waveod Studio does in Python: a .wav into a user IR
 * (studio/waveod_studio/irs.py) and a .nam into a Clone slot's A2-Lite capture (nam.py, src/nam/capture.h).
 */
import { RATE, SAMPLES, RATE_48, SAMPLES_48, FULL, NAME_MAX } from './irs.ts';

export class MediaError extends Error {}

// ---------------------------------------------------------------------- WAV
const FACTORY_PEAK = 8287945;           // peak of the factory cabs (-0.105 dBFS)
const FADE = 64;                        // samples of half-cosine fade when a longer IR is cut
const FORMATS: Record<number, string> = { 1: 'PCM', 3: 'float' };

export interface Wav { rate: number; channels: number; bits: number; fmt: string; frames: number; samples: Float64Array }

/** a .wav: its format and the first channel as floats in -1..1 */
export function readWav(data: Uint8Array): Wav {
  const v = new DataView(data.buffer, data.byteOffset, data.byteLength);
  const tagAt = (at: number) => String.fromCharCode(...data.subarray(at, at + 4));
  if (data.length < 12 || tagAt(0) !== 'RIFF' || tagAt(8) !== 'WAVE') throw new MediaError('not a WAV file');
  let fmt: DataView | null = null, raw: DataView | null = null;
  for (let pos = 12; pos + 8 <= data.length;) {
    const id = tagAt(pos), size = v.getUint32(pos + 4, true);
    const body = data.subarray(pos + 8, pos + 8 + size);
    if (id === 'fmt ') fmt = new DataView(body.buffer, body.byteOffset, body.byteLength);
    else if (id === 'data') {
      raw = new DataView(body.buffer, body.byteOffset, body.byteLength);
      if (fmt) break;
    }
    pos += 8 + size + (size & 1);
  }
  if (!fmt || fmt.byteLength < 16) throw new MediaError('the WAV has no format chunk');
  if (!raw) throw new MediaError('the WAV has no sound');
  let tag = fmt.getUint16(0, true);
  const channels = fmt.getUint16(2, true), rate = fmt.getUint32(4, true), bits = fmt.getUint16(14, true);
  if (tag === 0xfffe && fmt.byteLength >= 26) tag = fmt.getUint16(24, true);       // WAVE_FORMAT_EXTENSIBLE
  if (!FORMATS[tag]) throw new MediaError(`WAV format 0x${tag.toString(16)} is not read (PCM or float)`);
  if (channels < 1 || rate < 8000) throw new MediaError(`${channels} channels at ${rate} Hz is not a WAV this reads`);
  const width = bits >> 3;
  if ((tag === 1 && ![1, 2, 3, 4].includes(width)) || (tag === 3 && width !== 4 && width !== 8))
    throw new MediaError(`${bits}-bit ${FORMATS[tag]} is not read`);
  const align = fmt.getUint16(12, true) || width * channels;
  const frames = Math.floor(raw.byteLength / align);
  const samples = new Float64Array(frames);
  for (let k = 0; k < frames; k++) {
    const o = k * align;
    let x: number;
    if (tag === 3) x = width === 4 ? raw.getFloat32(o, true) : raw.getFloat64(o, true);
    else if (width === 1) x = (raw.getUint8(o) - 128) / 128;
    else if (width === 2) x = raw.getInt16(o, true) / 32768;
    else if (width === 3) x = (raw.getUint16(o, true) + raw.getInt8(o + 2) * 65536) / FULL;
    else x = raw.getInt32(o, true) / 2147483648;
    samples[k] = Number.isFinite(x) ? x : 0;
  }
  return { rate, channels, bits, fmt: FORMATS[tag], frames, samples };
}

/** windowed-sinc (Blackman, 32 zero crossings) resampling from src to dst Hz, at most nOut samples */
export function resample(x: Float64Array, src: number, dst = RATE, nOut = 0): Float64Array {
  if (src === dst) return nOut ? x.slice(0, nOut) : x.slice();
  const ratio = src / dst, fc = Math.min(1, dst / src) * 0.97, half = 32 / fc;
  const total = Math.floor(x.length / ratio);
  const out = new Float64Array(nOut ? Math.min(total, nOut) : total);
  for (let n = 0; n < out.length; n++) {
    const t = n * ratio;
    const lo = Math.max(0, Math.ceil(t - half)), hi = Math.min(x.length - 1, Math.trunc(t + half));
    let acc = 0;
    for (let k = lo; k <= hi; k++) {
      const d = k - t, u = d / half;
      if (Math.abs(u) >= 1) continue;
      const w = 0.42 + 0.5 * Math.cos(Math.PI * u) + 0.08 * Math.cos(2 * Math.PI * u);
      const s = d === 0 ? fc : Math.sin(Math.PI * fc * d) / (Math.PI * d);
      acc += x[k] * s * w;
    }
    out[n] = acc;
  }
  return out;
}

/** a .wav as a user IR slot holds it: 1024 samples at 44.1 kHz (2048 at 48 kHz: `at48`), and what was done to get them */
export function convertIr(data: Uint8Array, normalize = false, at48 = false) {
  const rate = at48 ? RATE_48 : RATE, n = at48 ? SAMPLES_48 : SAMPLES;
  const w = readWav(data);
  const src = w.samples;
  let peakIn = 0, total = 0;
  for (const x of src) {
    peakIn = Math.max(peakIn, Math.abs(x));
    total += x * x;
  }
  if (peakIn <= 0) throw new MediaError('the WAV is silent');
  const keep = Math.round(n * w.rate / rate);
  const r = resample(src, w.rate, rate, n + 1);
  const cut = r.length > n;
  const x = new Float64Array(n);
  x.set(r.subarray(0, n));
  if (cut) for (let k = 0; k < FADE; k++) x[n - FADE + k] *= 0.5 + 0.5 * Math.cos(Math.PI * (k + 1) / FADE);
  let peak = 0;
  for (const v of x) peak = Math.max(peak, Math.abs(v));
  if (peak <= 0) throw new MediaError('the start of the IR is silent');
  const gain = normalize ? FACTORY_PEAK / FULL / peak : 1;
  let clipped = 0, kept = 0;
  for (let k = 0; k < n; k++) {
    x[k] *= gain;
    if (Math.abs(x[k]) >= 1) clipped++;
  }
  for (let k = 0; k < Math.min(keep, src.length); k++) kept += src[k] * src[k];
  return {
    samples: Array.from(x),
    rate: w.rate, channels: w.channels, bits: w.bits, fmt: w.fmt, frames: w.frames,
    ms: (w.frames * 1000) / w.rate, peak_db: 20 * Math.log10(peakIn), kept: total > 0 ? kept / total : 0,
    resampled: w.rate !== rate, cut, normalized: normalize, gain_db: 20 * Math.log10(gain), clipped,
  };
}

/** a slot's name out of a file's */
export function slotName(file: string): string {
  const stem = file.replace(/^.*[\\/]/, '').replace(/(?!^)\.[^.]*$/, '');
  return Array.from(stem, (c) => (c.codePointAt(0)! < 256 ? c : '?')).join('').slice(0, NAME_MAX);
}

// ---------------------------------------------------------------------- NAM
const C = 3, HEAD_K = 16;
const KERNELS = [...Array(14).fill(6), 15, 15, ...Array(7).fill(6)] as number[];
const BASE = [1, 3, 7, 17, 41, 101, 239];
const DILATIONS = [...BASE, ...BASE, 1, 13, ...BASE];
export const NUM_WEIGHTS = C + KERNELS.reduce((n, k) => n + 9 * k + 3 + 3 + 9 + 3, 0) + HEAD_K * C + 2;   // 1871
const MAGIC = 0x324d414e, VERSION = 1, HEADER = 0x88, NATIVE_RATE = 1;          // src/nam/capture.h

type Json = Record<string, any>;

const same = (a: unknown, b: number[]) => Array.isArray(a) && a.length === b.length && a.every((v, i) => v === b[i]);

/** whether a network's configuration is the A2-Lite one (is_a2_shape() in NeuralAmpModelerCore) */
export function isA2Lite(cfg: Json | null | undefined): boolean {
  if (!cfg || typeof cfg !== 'object' || (cfg.layers ?? []).length !== 1 || cfg.head != null) return false;
  if (cfg.condition_dsp != null || (cfg.in_channels ?? 1) !== 1) return false;
  const la = cfg.layers[0] as Json;
  if (la.input_size !== 1 || la.condition_size !== 1 || la.channels !== C || la.bottleneck !== C ||
      !same(la.kernel_sizes, KERNELS) || !same(la.dilations, DILATIONS)) return false;
  const acts = (la.activation ?? []) as Json[];
  if (acts.length !== KERNELS.length ||
      !acts.every((a) => a?.type === 'LeakyReLU' && Math.abs((a.negative_slope ?? 0) - 0.01) < 1e-7)) return false;
  if (!((la.gating_mode?.length ? la.gating_mode : ['none']) as string[]).every((g) => g === 'none') || la.gated) return false;
  if (!((la.secondary_activation?.length ? la.secondary_activation : [null]) as unknown[]).every((s) => s == null)) return false;
  if (la.head1x1?.active) return false;
  const l1 = la.layer1x1 ?? {};
  if (!l1.active || (l1.groups ?? 1) !== 1) return false;
  const h = la.head ?? {};
  if (h.out_channels !== 1 || h.kernel_size !== HEAD_K || !h.bias || (h.head_dilation ?? 1) !== 1) return false;
  for (const k of ['conv_pre_film', 'conv_post_film', 'input_mixin_pre_film', 'input_mixin_post_film',
                   'activation_pre_film', 'activation_post_film', 'layer1x1_post_film', 'head1x1_post_film'])
    if (la[k] === true || la[k]?.active) return false;
  return (la.groups_input ?? 1) === 1 && (la.groups_input_mixin ?? 1) === 1 && la.slimmable == null;
}

/** the A2-Lite network (a model object) inside a .nam document, or null */
export function findLite(m: Json): Json | null {
  if (m.architecture === 'WaveNet' && isA2Lite(m.config)) return m;
  if (m.architecture === 'SlimmableContainer')
    for (const sub of m.config?.submodels ?? []) {
      const r = findLite(sub.model ?? {});
      if (r) return r;
    }
  return null;
}

/** the .nam's weight list in the engine's order (every per-tap matrix column-major) */
function packWeights(w: number[]): number[] {
  if (w.length !== NUM_WEIGHTS) throw new MediaError(`the network has ${w.length} weights, not ${NUM_WEIGHTS}`);
  let at = 0;
  const take = (n: number) => w.slice(at, (at += n));
  const out = take(C);                                          // rechannel
  for (const K of KERNELS) {
    const conv = new Array<number>(K * 9);
    for (let i = 0; i < C; i++)
      for (let j = 0; j < C; j++)
        for (let k = 0; k < K; k++) conv[k * 9 + j * C + i] = w[at++];
    out.push(...conv, ...take(C), ...take(C));                  // conv, its bias, the input mixin
    const l1 = new Array<number>(9);
    for (let i = 0; i < C; i++)
      for (let j = 0; j < C; j++) l1[j * C + i] = w[at++];
    out.push(...l1, ...take(C));                                // layer1x1 and its bias
  }
  const head = new Array<number>(HEAD_K * C);
  for (let j = 0; j < C; j++)
    for (let k = 0; k < HEAD_K; k++) head[k * C + j] = w[at++];
  out.push(...head, ...take(2));                                // head bias, head scale
  return out;
}

const CRC = Array.from({ length: 256 }, (_, n) => {
  let c = n;
  for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  return c >>> 0;
});
function crc32(b: Uint8Array): number {
  let c = 0xffffffff;
  for (const x of b) c = CRC[(c ^ x) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

/** the bytes a Clone slot holds for a parsed .nam, and what they hold; nativeRate: a 48 kHz model runs at 44.1 kHz */
export function namCapture(m: Json, nativeRate = false) {
  const lite = findLite(m);
  if (!lite) throw new MediaError('the .nam has no A2-Lite network');
  const w = packWeights(lite.weights);
  const meta = lite.metadata || m.metadata || {};
  const loudness: number | null = meta.loudness ?? null;
  const fs = Number(lite.sample_rate || m.sample_rate || 48000);
  const data = new Uint8Array(HEADER + 4 * w.length);
  const v = new DataView(data.buffer);
  w.forEach((x, i) => v.setFloat32(HEADER + 4 * i, x, true));
  v.setUint32(0, MAGIC, true);
  v.setUint16(4, VERSION, true);
  v.setUint16(6, w.length, true);
  v.setFloat32(8, loudness ?? -18, true);
  v.setFloat32(12, fs, true);
  v.setUint32(16, crc32(data.subarray(HEADER)), true);
  v.setUint32(20, nativeRate ? NATIVE_RATE : 0, true);
  return { data, weights: w.length, loudness, sample_rate: fs, bytes: data.length,
           rate48: fs > 47000 && fs < 49000 };
}
