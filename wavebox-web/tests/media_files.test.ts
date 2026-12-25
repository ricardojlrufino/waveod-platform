// The page's file conversions against waveod Studio's (waveod_studio/irs.py, nam.py): the same bytes out of the same files.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, writeFileSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { convertIr, namCapture, NUM_WEIGHTS, slotName } from '../src/proto/media.ts';
import { pack } from '../src/proto/irs.ts';

/** waveOD's: WAVEOD_DIR, else the folder beside this one */
const studio = join(process.env.WAVEOD_DIR || fileURLToPath(new URL('../../waveod/', import.meta.url)), 'studio');

/** runs Python beside the studio package; null when there is no python3 */
function python(code: string, args: string[]) {
  const r = spawnSync('python3', ['-c', code, ...args], { cwd: studio, encoding: 'utf-8', maxBuffer: 1 << 26 });
  if (r.error) return null;
  assert.equal(r.status, 0, r.stderr);
  return r.stdout;
}

function wav(rate: number, bits: number, channels: number, frames: number) {
  const width = bits / 8, size = frames * channels * width;
  const b = Buffer.alloc(44 + size);
  b.write('RIFF', 0); b.writeUInt32LE(36 + size, 4); b.write('WAVEfmt ', 8); b.writeUInt32LE(16, 16);
  b.writeUInt16LE(1, 20); b.writeUInt16LE(channels, 22); b.writeUInt32LE(rate, 24); b.writeUInt32LE(rate * channels * width, 28);
  b.writeUInt16LE(channels * width, 32); b.writeUInt16LE(bits, 34); b.write('data', 36); b.writeUInt32LE(size, 40);
  for (let i = 0; i < frames; i++)
    for (let c = 0; c < channels; c++)
      b.writeIntLE(Math.round(Math.sin(i * 0.21) * Math.exp(-i / 300) * (2 ** (bits - 2))), 44 + (i * channels + c) * width, width);
  return b;
}

test('a .wav becomes the IR Studio makes', () => {
  const dir = mkdtempSync(join(tmpdir(), 'wvmedia-'));
  try {
    for (const [rate, bits, ch, frames, norm] of [[44100, 16, 1, 500, false], [48000, 24, 2, 3000, true], [96000, 16, 1, 4000, false]] as const) {
      const file = join(dir, `${rate}.wav`);
      writeFileSync(file, wav(rate, bits, ch, frames));
      const out = python('import sys; from waveod_studio import irs; x, i = irs.convert(sys.argv[1], sys.argv[2] == "1"); ' +
                         'sys.stdout.write(irs.pack(x).hex())', [file, norm ? '1' : '0']);
      if (out === null) return;
      const ours = pack(convertIr(readFileSync(file), norm).samples);
      const theirs = Buffer.from(out, 'hex');
      assert.equal(ours.length, theirs.length);
      // the sinc's last bit may differ between the two maths libraries: one step of the 24-bit value
      for (let i = 0; i < ours.length; i += 4)
        assert.ok(Math.abs(Buffer.from(ours).readInt32LE(i) - theirs.readInt32LE(i)) <= 1, `sample ${i / 4} at ${rate} Hz`);
    }
  } finally {
    rmSync(dir, { recursive: true });
  }
});

test('a .nam becomes the capture Studio makes', () => {
  const dir = mkdtempSync(join(tmpdir(), 'wvmedia-'));
  try {
    const kernels = [...Array(14).fill(6), 15, 15, ...Array(7).fill(6)];
    const base = [1, 3, 7, 17, 41, 101, 239];
    const lite = {
      architecture: 'WaveNet', sample_rate: 48000, metadata: { loudness: -14.5 },
      weights: Array.from({ length: NUM_WEIGHTS }, (_, i) => Math.sin(i) / 3),
      config: { head: null, layers: [{
        input_size: 1, condition_size: 1, channels: 3, bottleneck: 3, kernel_sizes: kernels,
        dilations: [...base, ...base, 1, 13, ...base],
        activation: kernels.map(() => ({ type: 'LeakyReLU', negative_slope: 0.01 })),
        layer1x1: { active: true, groups: 1 }, head: { out_channels: 1, kernel_size: 16, bias: true },
      }] },
    };
    const file = join(dir, 'amp.nam');
    for (const [doc, native] of [[lite, false], [{ architecture: 'SlimmableContainer', config: { submodels: [{ model: lite }] } }, true]] as const) {
      writeFileSync(file, JSON.stringify(doc));
      const out = python('import sys; from waveod_studio import nam; ' +
                         'sys.stdout.write(nam.capture(sys.argv[1], sys.argv[2] == "1")[0].hex())', [file, native ? '1' : '0']);
      if (out === null) return;
      assert.equal(Buffer.from(namCapture(JSON.parse(readFileSync(file, 'utf-8')), native).data).toString('hex'), out);
    }
    assert.throws(() => namCapture({ architecture: 'LSTM' }), /A2-Lite/);
  } finally {
    rmSync(dir, { recursive: true });
  }
});

test('a slot name is the file name, shortened', () => {
  assert.equal(slotName('/x/My Cabinet 4x12 Vintage.wav'), 'My Cabinet 4x12 ');
  assert.equal(slotName('a.b.nam'), 'a.b');
});
