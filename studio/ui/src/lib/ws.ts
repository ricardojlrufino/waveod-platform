// The page without the Python app: it talks to waveod-desktop (or anything that answers waveod's editor protocol
// over a WebSocket), or to the GP-150 pedal over Web MIDI, with studio/web's client. The files it needs are picked
// and converted in the browser.
// What this backend does not answer is not offered by the screens (store.svelte.ts `limited`).

import type { Backend } from './api';
import type { MarketAnswer } from './api';
import type { CloneSlot, IrFile, IrSlot, LinkStatus, NamFile, PresetDetail, PresetFile , T3kKind, T3kState } from './types';
import { openWebSocket } from '../../../web/src/transport/websocket.ts';
import { openMidi } from '../../../web/src/transport/webmidi.ts';
import type { Transport } from '../../../web/src/transport/types.ts';
import { Link } from '../../../web/src/proto/link.ts';
import { Pedal } from '../../../web/src/proto/pedal.ts';
import { Preset, ROUTE, SCENES, CONTROLS, SLOTS, preset_label } from '../../../web/src/proto/wvpreset.ts';
import { SLOTS as IR_SLOTS, pack, unpack } from '../../../web/src/proto/irs.ts';
import { T3K_OP } from '../../../web/src/proto/pedal.ts';
import { t } from './i18n.svelte';
import { installedVfx, readVfx, splitContainer, vfxSlotsFor } from '../../../web/src/proto/vfx.ts';
import { convertIr, findLite, namCapture, slotName } from '../../../web/src/proto/media.ts';

const RETRY_MS = 1000;

/** what the page talks to: how to open it, and how the screens name it */
interface Peer { transport: 'desktop' | 'midi'; name: string; where: string; open: () => Promise<Transport> }
const CLONE_KINDS = ['—', 'Factory', 'NAM 44.1 kHz', 'NAM 48 kHz', 'NAM (?)'];

/** a file the user picks, or null when the dialog is closed */
function pickFile(accept: string): Promise<File | null> {
  return new Promise((resolve) => {
    const input = document.createElement('input');
    input.type = 'file';
    input.accept = accept;
    input.addEventListener('change', () => resolve(input.files?.[0] ?? null));
    input.addEventListener('cancel', () => resolve(null));
    input.click();
  });
}

/** what the presets screen shows of a stored preset (webapp.preset_view, without the lanes of its miniature) */
function presetView(index: number, origin: number, data: Uint8Array): PresetDetail {
  const pr = Preset.decode(data);
  const m = pr.main();
  const chain = pr.chain();
  const route = pr.chunk(ROUTE);
  const stored = !!route && route.length >= 4 + SLOTS;
  const signed = (x: number) => (x > 127 ? x - 256 : x);
  const sc = pr.scenes();
  return {
    index, origin, name: pr.name, style: pr.style.trim(), volume: m?.volume ?? null, bpm: m?.bpm ?? null, bytes: data.length,
    route: stored ? { mode: route![1], split: route![2], merge: route![3] } : { mode: 0, split: 1, merge: 4 },
    blocks: chain.map((s, at) => ({ slot: s.slot, on: !!s.on, menu: s.menu, index: s.index, id: s.id,
                                    cell: stored ? signed(route![4 + s.slot]) : at })),
    scenes: { own: !!pr.chunk(SCENES), active: sc.active, names: sc.scenes.map((x) => x.name),
              on: sc.scenes.map((x) => Object.entries(x.on).filter(([, on]) => on).map(([s]) => Number(s))),
              params: sc.params.length },
    mods: pr.mods().filter((x) => x.type !== 'off').length,
    controls: !!pr.chunk(CONTROLS),
  };
}

class DesktopBackend {
  private pedal: Pedal | null = null;
  private connecting = false;
  private tried = 0;
  private files = new Map<string, Uint8Array>();    // the picked files, by the "path" the screens pass back
  private erased: { index: number; data: Uint8Array } | null = null;
  private link: LinkStatus;
  private peer: Peer;

  constructor(peer: Peer) {
    this.peer = peer;
    this.link = { phase: 'searching', message: '', transport: peer.transport, attempts: 0, connections: 0,
                  name: peer.name, version: '', protocol: 0 };
  }

  private get p(): Pedal {
    if (!this.pedal) throw new Error(`${this.peer.name} is not connected`);
    return this.pedal;
  }

  /** one attempt at a time; a hidden page does not take the server back from the one in front (it has one client) */
  private async connect() {
    if (this.pedal || this.connecting || Date.now() - this.tried < RETRY_MS || (document.hidden && this.link.connections)) return;
    this.connecting = true;
    this.tried = Date.now();
    this.link = { ...this.link, attempts: this.link.attempts + 1 };
    let transport: Transport | null = null;
    try {
      transport = await this.peer.open();
      const link = new Link(transport);
      transport.onClose(() => {
        link.close();
        this.pedal = null;
        this.link = { ...this.link, phase: 'searching' };
      });
      const pedal = new Pedal(link);
      const info = await pedal.info();
      this.pedal = pedal;
      this.link = { ...this.link, phase: 'connected', message: '', connections: this.link.connections + 1,
                    version: info.version, protocol: info.protocol };
    } catch (e) {
      void transport?.close();
      const why = this.peer.transport === 'midi' && e instanceof Error ? e.message : this.peer.where;
      this.link = { ...this.link, phase: 'searching', message: `${this.peer.name}: ${why}` };
    } finally {
      this.connecting = false;
    }
  }

  async prefs() {
    try { return JSON.parse(localStorage.getItem('waveod.prefs') ?? '{}') as Record<string, unknown>; } catch { return {}; }
  }
  async setPrefs(changes: Record<string, unknown>) {
    localStorage.setItem('waveod.prefs', JSON.stringify({ ...(await this.prefs()), ...changes }));
  }
  async setLanguage() {}
  async status() {
    void this.connect();
    return this.link;
  }
  async retry() { this.tried = 0; void this.connect(); }
  /** the pedal does not answer them: asking would only hold the queue until the timeout */
  async meters() { return this.pedal && this.peer.transport === 'desktop' ? this.pedal.meters().catch(() => null) : null; }
  async progress() { return null; }

  async hello() {
    const l = this.link;
    return { connected: !!this.pedal, transport: l.transport, name: l.name, version: l.version, protocol: l.protocol };
  }

  // ------------------------------------------------------------------ the chain screen
  rig() { return this.p.rig(); }
  block(slot: number) { return this.p.block(slot); }
  catalog(menu: number) { return this.p.catalog(menu); }
  edit(op: number, a = 0, b = 0, c = 0, value = 0, text?: string) { return this.p.edit(op, a, b, c, value, text); }

  // ------------------------------------------------------------------ the presets screen
  presets() { return this.p.presets(); }
  load(index: number) { return this.p.load(index); }
  async preset(index: number) {
    const { origin, data } = await this.p.get(index);
    return presetView(index, origin, data);
  }
  async rename(index: number, name: string) {
    const pr = Preset.decode((await this.p.get(index)).data);
    pr.name = name.trim().slice(0, 17).trimEnd();
    await this.p.put(index, pr.encode());
    return pr.name;
  }
  move(src: number, dst: number) { return this.p.move(src, dst); }
  copy(src: number, dst: number) { return this.p.copy(src, dst); }
  async erase(index: number) {
    const { data } = await this.p.get(index);
    await this.p.erase(index);
    this.erased = { index, data };
  }
  async undoErase(index: number) {
    const kept = this.erased;
    if (kept?.index !== index || (await this.p.get(index)).origin !== 2)
      throw new Error(`${preset_label(index)}: the deleted preset cannot be put back`);
    await this.p.put(index, kept.data);
    this.erased = null;
  }

  async exportPreset(index: number) {
    const { data } = await this.p.get(index);
    const name = Preset.decode(data).name.trim().replace(/[\\/:*?"<>|]/g, '_');
    const file = `${preset_label(index)} ${name}`.trim() + '.wvp';
    const a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([Uint8Array.from(data)]));
    a.download = file;
    a.click();
    URL.revokeObjectURL(a.href);
    return { file, pack: false, clones: 0, irs: 0, modules: 0, missing: [] };
  }

  private async pick(accept: string) {
    const file = await pickFile(accept);
    if (!file) return null;
    const path = `${this.files.size}/${file.name}`;
    const data = new Uint8Array(await file.arrayBuffer());
    this.files.set(path, data);
    return { path, file: file.name, data };
  }

  private kept(path: string) {
    const data = this.files.get(path);
    if (!data) throw new Error(`${path}: the file is not there any more, pick it again`);
    return data;
  }

  async pickPreset(): Promise<PresetFile | null> {
    const f = await this.pick('.wvp');
    if (!f) return null;
    const pr = Preset.decode(f.data);
    return { path: f.path, file: f.file, name: pr.name, blocks: pr.chain().length, pack: false };
  }
  async importPreset(index: number, path: string) {
    const data = this.kept(path);
    Preset.decode(data);
    await this.p.put(index, data);
  }

  // ------------------------------------------------------------------ user IRs
  async irs(): Promise<IrSlot[]> {
    const names = await this.p.ir_names();
    const slots = await this.p.user_irs();
    return Array.from({ length: IR_SLOTS }, (_, i) => ({
      slot: i, name: slots[i]?.name || names[i], used: !!slots[i], samples: slots[i] ? unpack(slots[i]!.data) : null }));
  }
  /** whether the program runs at 48 kHz: its block of 64 samples lasts 1.33 ms, not 1.45 */
  private async at48() { return (await this.p.info()).engine === 'gp150' || (await this.p.meters()).period_ms < 1.4; }
  async irPreview(path: string, normalize: boolean): Promise<IrFile> {
    const file = path.slice(path.indexOf('/') + 1);
    return { ...convertIr(this.kept(path), normalize, await this.at48()), path, file, name: slotName(file) };
  }
  // TONE3000: the flow runs in the program (platform/desktop/t3k.c); here its sign-in window and its states
  private popup: Window | null = null;
  private async t3kRead() {
    const line = await this.p.t3k(T3K_OP.STATE);
    return (line ? JSON.parse(line) : { state: 'loading' }) as { state: string; url?: string; error?: string; name?: string };
  }
  private t3kDrop() { this.popup?.close(); this.popup = null; }
  async t3kBegin(kind: T3kKind) {
    this.t3kDrop();
    this.popup = window.open('', 'tone3000', 'width=520,height=780');      // at once: still the user's click
    try {
      await this.p.t3k(T3K_OP.BEGIN, kind === 'ir' ? 1 : 0);
      for (let k = 0; k < 40; k++) {
        const s = await this.t3kRead();
        if (s.state === 'error') throw new Error(t3kError(s.error));
        if (s.url) {
          if (this.popup) { this.popup.opener = null; this.popup.location.href = s.url; }
          else window.open(s.url, '_blank', 'noopener');
          return { window: !!this.popup };
        }
        await new Promise((r) => setTimeout(r, 250));
      }
      throw new Error(t3kError('no_answer'));
    } catch (e) {
      this.t3kDrop();
      throw e;
    }
  }
  async t3kState() {
    const s = await this.t3kRead();
    if (s.state === 'waiting' && this.popup?.closed) return { state: 'canceled' } as T3kState;
    if (s.state === 'tone' || s.state === 'error' || s.state === 'canceled') this.t3kDrop();
    return (s.state === 'error' ? { state: 'error', error: t3kError(s.error) } : s) as T3kState;
  }
  async t3kCancel() { this.t3kDrop(); await this.p.t3k(T3K_OP.CANCEL); }
  async t3kShow() { this.popup?.focus(); }
  async t3kOpen(url: string) {
    if (url.startsWith('https://www.tone3000.com')) window.open(url, '_blank', 'noopener');
  }
  async t3kFetch(modelId: number) {
    await this.p.t3k(T3K_OP.FETCH, modelId);
    for (let k = 0; k < 600; k++) {
      const s = await this.t3kRead();
      if (s.state === 'fetch_error' || s.state === 'error') throw new Error(t3kError(s.error));
      if (s.state === 'fetched') {
        await new Promise((r) => setTimeout(r, 400));                  // the program reads its folders again
        return null;
      }
      await new Promise((r) => setTimeout(r, 300));
    }
    throw new Error(t3kError('no_answer'));
  }
  async marketCommand(command: string, seq: number) { await this.p.market_command(command, seq); }
  async marketState() {
    const line = await this.p.market_state();
    return line ? (JSON.parse(line) as MarketAnswer) : null;
  }
  async importVfx() {
    const f = await this.pick('.vfx');
    if (!f) return null;
    if (this.peer.transport === 'midi') await this.installVfx(f.data);
    else await this.p.vfx_import(f.data);
    return f.file;
  }
  /** the GP-150: the container into slots (in parts when larger than one), then the pedal restarts to list it */
  private async installVfx(file: Uint8Array) {
    const c = readVfx(file), parts = splitContainer(c);
    const id = new DataView(c.buffer, c.byteOffset, c.byteLength).getUint32(36, true);
    const slots = vfxSlotsFor(await this.p.vfx_slots(), c[34], id, parts.length);
    for (let i = 0; i < parts.length; i++) await this.p.vfx_write(slots[i], parts[i]);
    await this.p.vfx_reload();
  }
  async vfxInstalled() { return installedVfx(await this.p.vfx_slots()); }
  async pickIr() {
    const f = await this.pick('.wav');
    return f ? this.irPreview(f.path, false) : null;
  }
  async writeIr(slot: number, path: string, name: string, normalize: boolean) {
    const { samples } = convertIr(this.kept(path), normalize, await this.at48());
    await this.p.write_ir(slot, name.trim() || slotName(path), pack(samples));
    return this.irs();
  }
  async renameIr(slot: number, name: string) {
    await this.p.rename_ir(slot, name);
    return this.p.ir_names();
  }

  // ------------------------------------------------------------------ NAM captures
  async clones(): Promise<CloneSlot[]> {
    return (await this.p.clones()).map((s) => ({ ...s, kind_text: CLONE_KINDS[s.kind as number] ?? '?' }) as CloneSlot);
  }
  private nam(data: Uint8Array) {
    const m = JSON.parse(new TextDecoder().decode(data));
    if (!m || typeof m !== 'object' || !m.architecture) throw new Error('not a .nam file');
    return m;
  }
  async pickNam(): Promise<NamFile | null> {
    const f = await this.pick('.nam');
    if (!f) return null;
    const m = this.nam(f.data);
    const base = { path: f.path, file: f.file, name: slotName(f.file), arch: String(m.architecture), convert: false,
                   di: 'builtin' as const };
    if (!findLite(m)) throw new Error(`${f.file}: only A2-Lite captures play on the desktop`);
    const { data: _, ...info } = namCapture(m);
    return { ...base, ...info, lite: true };
  }
  async writeNam(slot: number, path: string, name: string, native: boolean) {
    const { data } = namCapture(this.nam(this.kept(path)), native);
    await this.p.write_clone(slot, name.trim() || slotName(path), data);
    return this.clones();
  }
}

export function desktopBackend(url: string): Backend {
  return backendFor({ transport: 'desktop', name: 'waveOD Desktop', where: url, open: () => openWebSocket(url) });
}

/** the GP-150 pedal on its USB MIDI port; `name` picks another port, or is the WebSocket of the emulated pedal
 *  (tools/gp150/emu_bridge.py) */
export function midiBackend(name?: string): Backend {
  if (name?.startsWith('ws://'))
    return backendFor({ transport: 'midi', name: 'GP-150 (emulator)', where: name, open: () => openWebSocket(name) });
  const want = new RegExp(name || 'GP-150', 'i');
  return backendFor({ transport: 'midi', name: 'GP-150', where: 'USB MIDI', open: () => openMidi(want) });
}

function backendFor(peer: Peer): Backend {
  const backend = new DesktopBackend(peer);
  // every other call of the interface: said plainly if something still reaches it
  return new Proxy(backend, {
    get(target, name) {
      const found = Reflect.get(target, name);
      if (typeof found === 'function') return found.bind(target);
      if (found !== undefined || name === 'then') return found;
      return async () => { throw new Error(`${String(name)}: not available on ${peer.name}`); };
    },
  }) as unknown as Backend;
}

/** a flow's error code in words (webapp.Api._t3k_text) */
function t3kError(code = '') {
  const known = { access_denied: 'py.t3k_denied', state_mismatch: 'py.t3k_state', http_429: 'py.t3k_busy',
                  file_too_large: 'py.t3k_too_large', invalid_grant: 'py.t3k_expired', session_expired: 'py.t3k_expired',
                  http_403: 'py.t3k_private', http_404: 'py.t3k_gone' } as const;
  return code in known ? t(known[code as keyof typeof known]) : t('py.t3k_failed', { error: code });
}
