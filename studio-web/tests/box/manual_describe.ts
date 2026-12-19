import { openWebSocket } from '../../src/transport/websocket.ts';
import { Link } from '../../src/proto/link.ts';
import { Pedal } from '../../src/proto/pedal.ts';
import { Preset } from '../../src/proto/wvpreset.ts';
const t = await openWebSocket('ws://127.0.0.1:18772/');
const p = new Pedal(new Link(t, 20000));
const r = Preset.decode((await p.get(0)).data);
console.log('slots of 0', JSON.stringify(r.slots().map((s) => [s.slot, s.menu, s.index, s.id])));
const sl = r.chunks.filter(([tag]) => tag === 0x10 || r.slots().length);
const d0 = await p.describe(0);
console.log('describe 0 (playing?)', d0.blocks.map((b) => `${b.slot}:${b.name}(${b.params.length})`).join(' '));
for (const [menu, id] of [[5, 27], [5, 999]] as const) {
  const q = Preset.decode((await p.get(0)).data);
  const n = q.slots().length;
  const tag = [...new Set(q.chunks.map((c) => c[0]))].find((g) => q.chunks.filter((c) => c[0] === g).length === n && q.chunks.find((c) => c[0] === g)![1].length >= 10)!;
  const i = q.chunks.findIndex((c) => c[0] === tag && c[1][0] === 5);
  const b = q.chunks[i][1]; const v = new DataView(b.buffer, b.byteOffset, b.byteLength);
  v.setInt8(2, menu); v.setInt16(3, 7, true); v.setUint32(5, id, true);
  q.name = 'Gate test'; await p.put(120, q.encode());
  const d = await p.describe(120);
  console.log('describe 120', JSON.stringify(d.blocks.map((b) => ({ slot: b.slot, menu: b.menu, name: b.name, params: b.params.map((x) => `${x.name}[${x.min}..${x.max}/${x.step}]`) }))));
}
await p.erase(120);
await t.close();
