// The web editor's client (wavebox-web: WAVEBOX_WEB_DIR), which plays the page's side of the tests here, and waveOD's tree for the
// firmware's sources (WAVEOD_DIR); else the folders beside this tree. The types come from the folder beside.
import { existsSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

export const waveod = process.env.WAVEOD_DIR || fileURLToPath(new URL('../../../waveod/', import.meta.url));
const web = process.env.WAVEBOX_WEB_DIR || fileURLToPath(new URL('../../../wavebox-web/', import.meta.url));

async function load<T>(file: string): Promise<T> {
  const path = join(web, 'src', file);
  if (!existsSync(path)) throw new Error(`missing ${path}: set WAVEBOX_WEB_DIR to wavebox-web`);
  return await import(pathToFileURL(path).href) as T;
}

export const { openWebSocket } = await load<typeof import('../../../wavebox-web/src/transport/websocket.ts')>('transport/websocket.ts');
const link = await load<typeof import('../../../wavebox-web/src/proto/link.ts')>('proto/link.ts');
const pedal = await load<typeof import('../../../wavebox-web/src/proto/pedal.ts')>('proto/pedal.ts');
export const { MAIN, Preset, SLOT } = await load<typeof import('../../../wavebox-web/src/proto/wvpreset.ts')>('proto/wvpreset.ts');
export const { VFX_ROOM } = await load<typeof import('../../../wavebox-web/src/proto/vfx.ts')>('proto/vfx.ts');
export const { Link, PedalError } = link;
export const { Pedal, EDIT_OP } = pedal;
export type Pedal = import('../../../wavebox-web/src/proto/pedal.ts').Pedal;
export type { Transport } from '../../../wavebox-web/src/transport/types.ts';
