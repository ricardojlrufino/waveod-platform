import { readFileSync } from 'node:fs';
import { openWebSocket } from '../../src/transport/websocket.ts';
import { Link } from '../../src/proto/link.ts';
import { Pedal } from '../../src/proto/pedal.ts';
import { Preset } from '../../src/proto/wvpreset.ts';
const dir = '/media/ricardo/Work/Testes/Matribox1_WebController/Fw_RevEng/GP-150_V1.1.1/UnpackedEffects/CONVERTE_VFX/';
function container(f: string): Uint8Array {
  const doc = JSON.parse(readFileSync(dir + f, 'utf8'));
  const b = doc.builds.find((x: any) => x.target === 'vfx-arm64') ?? doc.builds.find((x: any) => x.target === 'gp150');
  return new Uint8Array(Buffer.from(b.binary.data, 'base64'));
}
const files = process.argv.slice(2);
const t = await openWebSocket('ws://127.0.0.1:18772/');
const p = new Pedal(new Link(t, 20000));
let slot = 1;
for (const f of files) {
  try { await p.vfx_write(slot, new Uint8Array(container(f))); console.log('write', f, 'slot', slot, 'ok'); slot++; }
  catch (e) { console.log('write', f, 'FAILED', String(e)); }
}
await p.vfx_reload();
const s = (await p.vfx_slots());
console.log('slots', JSON.stringify(s).slice(0, 600));
await t.close();
