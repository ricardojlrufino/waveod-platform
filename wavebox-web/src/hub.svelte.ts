// What ToneFX Hub says of the effects imported here (cover, author, description, knobs): its listings are public, read
// with Firestore's REST API. An imported effect is matched by its block and the effect id folded into its block id
// (platform/desktop/vfx.c, desktop_vfx_id). The last answer is kept, so the cards also show offline.
// Of an effect that is not there, the card shows what its own file says (ownAbout).
import type { CatalogItem } from '$studio/lib/types';

const DOCS = 'https://firestore.googleapis.com/v1/projects/tonefx-marketplace/databases/(default)/documents/effects?pageSize=300';
const FILES = 'https://firebasestorage.googleapis.com/v0/b/tonefx-marketplace.firebasestorage.app/o/';
const KEPT = 'waveod.hub';
const MENUS: Record<string, number> = { NR: 0, PRE: 1, WAH: 2, DST: 3, AMP: 4, EQ: 7, MOD: 8, DLY: 9, RVB: 10 };     // waveod's menus

export interface HubEffect {
  menu: number; fxid: number; slot: string; author: string; description: string; knobs: string[]; price: number;
  cover: string | null; community: boolean; license: string | null; dsp: number | null;
}

/** what an imported .vfx file says of itself */
export interface OwnAbout { knobs: string[]; description: string | Record<string, string> }

/** waveod-desktop's answer to `vfx` (platform/desktop/host.c), by block id. The descriptions are JSON the program did not check */
export function ownAbout(line: string): Map<number, OwnAbout> {
  const out = new Map<number, OwnAbout>();
  for (const x of JSON.parse(line || '[]') as { id: number; knobs: string[]; about?: string }[]) {
    let description: OwnAbout['description'] = '';
    try {
      const d = JSON.parse(x.about ?? '""');
      if (typeof d === 'string') description = d;
      else if (d && typeof d === 'object') description = Object.fromEntries(Object.entries(d).filter(([, v]) => typeof v === 'string')) as Record<string, string>;
    } catch { /* not JSON: none */ }
    out.set(x.id >>> 0, { knobs: x.knobs, description });
  }
  return out;
}

/** a description in the language, or in English, or in the first there is */
export function inLang(d: OwnAbout['description'], lang: string): string {
  if (typeof d === 'string') return d;
  return d[lang] ?? d[lang.split('-')[0]] ?? d.en ?? Object.values(d)[0] ?? '';
}

type Value = Record<string, any>;
function value(v: Value): any {
  const [kind, x] = Object.entries(v)[0];
  if (kind === 'mapValue') return Object.fromEntries(Object.entries((x.fields ?? {}) as Record<string, Value>).map(([k, w]) => [k, value(w)]));
  if (kind === 'arrayValue') return ((x.values ?? []) as Value[]).map(value);
  return kind === 'integerValue' ? Number(x) : x;
}

const url = (path: string) => FILES + encodeURIComponent(path) + '?alt=media';

function listing(doc: { name: string; fields: Record<string, Value> }): HubEffect {
  const e: any = value({ mapValue: { fields: doc.fields } });
  const id = doc.name.split('/').pop()!;
  const folder = e.channel === 'community' ? `community/${e.authorId}/${id}` : `published/${id}`;
  return {
    menu: MENUS[e.slot] ?? -1, fxid: parseInt(e.fxid, 16) >>> 0, slot: String(e.slot ?? ''), author: String(e.author ?? ''),
    description: String(e.description ?? ''), knobs: (e.knobs ?? []).map(String), price: Number(e.price ?? 0),
    cover: e.coverPath ? url(e.coverPath) : e.files?.cover ? url(`${folder}/v${e.version ?? 1}/${e.files.cover}`) : null,
    community: e.channel === 'community', license: e.openSource ? String(e.license ?? '') : null,
    dsp: typeof e.dsp === 'number' ? e.dsp : null,
  };
}

const kept = (): HubEffect[] => {
  try { return JSON.parse(localStorage.getItem(KEPT) ?? '[]'); } catch { return []; }
};

class Hub {
  effects = $state.raw<HubEffect[]>(kept());

  async load() {
    try {
      const r = await fetch(DOCS);
      if (!r.ok) return;
      this.effects = ((await r.json()).documents ?? []).map(listing);
      localStorage.setItem(KEPT, JSON.stringify(this.effects));
    } catch { /* offline, or no storage: what was kept stays */ }
  }

  /** the listing of an imported block, when the hub has it */
  of(menu: number, item: CatalogItem): HubEffect | undefined {
    return this.effects.find((e) => e.menu === menu && (0x8000 | ((e.fxid ^ (e.fxid >>> 15)) & 0x7fff)) === (item.id & 0xffff));
  }
}

export const hub = new Hub();
