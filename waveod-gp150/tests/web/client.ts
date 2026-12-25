// The web editor's client (waveOD's studio/web), which plays the pedal's and the box's side of the tests here:
// WAVEOD_DIR, else ../waveod beside this tree. The types come from the folder beside.
import { existsSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

export const waveod = process.env.WAVEOD_DIR || fileURLToPath(new URL('../../../waveod/', import.meta.url));

async function load<T>(file: string): Promise<T> {
  const path = join(waveod, 'studio', 'web', 'src', file);
  if (!existsSync(path)) throw new Error(`missing ${path}: set WAVEOD_DIR to waveOD's tree`);
  return await import(pathToFileURL(path).href) as T;
}

export const { openWebSocket } = await load<typeof import('../../../waveod/studio/web/src/transport/websocket.ts')>('transport/websocket.ts');
const link = await load<typeof import('../../../waveod/studio/web/src/proto/link.ts')>('proto/link.ts');
const pedal = await load<typeof import('../../../waveod/studio/web/src/proto/pedal.ts')>('proto/pedal.ts');
export const { MAIN, Preset, SLOT } = await load<typeof import('../../../waveod/studio/web/src/proto/wvpreset.ts')>('proto/wvpreset.ts');
export const { VFX_ROOM } = await load<typeof import('../../../waveod/studio/web/src/proto/vfx.ts')>('proto/vfx.ts');
export const { Link, PedalError } = link;
export const { Pedal, EDIT_OP } = pedal;
export type Pedal = import('../../../waveod/studio/web/src/proto/pedal.ts').Pedal;
export type { Transport } from '../../../waveod/studio/web/src/transport/types.ts';
