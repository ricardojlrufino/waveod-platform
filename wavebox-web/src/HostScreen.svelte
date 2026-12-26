<!--
  waveod-desktop's own settings: the sound card, the levels, the file of the presets and the folders of effects, IRs and
  captures. The program answers for them (platform/desktop/host.c); a change applies at once and is kept there.
-->
<script lang="ts">
  import { onMount } from 'svelte';
  import { t } from '$studio/lib/i18n.svelte';
  import { errorText } from '$studio/lib/api';
  import { studio } from '$studio/lib/store.svelte';
  import FilePicker, { type Pick } from './FilePicker.svelte';
  import { say, type TextKey } from './texts.ts';

  interface State {
    rate: number; frames: number; in: number; out: number; out_mono: number; periods: number; in_gain: number; out_gain: number;
    inputs: number; outputs: number; playing: number; late: number; worst_us: number; in_peak: number; out_peak: number;
    peaks: number[]; cards: number; card: string; out_card: string; error: string;
    store: string; vfx: string; irs: string; nam: string; found: number[]; skipped: number;
  }
  interface Card { id: string; name: string }

  const POLL_MS = 200, HOLD = 5;                    // the channels with sound are held for a second
  const GAIN_DB = 24, FLOOR_DB = -60, SOUND = 0.00316;      // -50 dBFS
  const PERIODS = Array.from({ length: 15 }, (_, i) => i + 2);
  const FOLDERS = ['vfx', 'irs', 'nam'] as const;

  /** the first run's last step: the sound alone, and the way on */
  let { wizard }: { wizard?: () => void } = $props();

  let s = $state<State | null>(null);
  let cards = $state<{ inputs: Card[]; outputs: Card[] }>({ inputs: [], outputs: [] });
  let heard = $state<string>('-');
  let pick = $state<Pick | null>(null);
  let busy = $state(false);
  let silent = $state('');                          // why there is nothing to show: a wavebox has no such screen
  let listed = -1, held: number[] = [], turns = 0;

  const host = async <T,>(command: string) => {
    const line = await studio.direct((b) => b.host!(command));
    return (line ? JSON.parse(line) : null) as T;
  };
  const db = (x: number) => (x > 0.001 ? 20 * Math.log10(x) : FLOOR_DB);
  const level = (x: number) => Math.min(100, 100 - (db(x) / FLOOR_DB) * 100);
  const chosen = $derived(!!s && !!(s.card || s.out_card));
  const status = $derived(!s ? '' : !s.playing ? say(chosen ? 'host_stopped' : 'host_choose_dev') : say('host_running', {
    rate: s.rate, ms: (((s.periods + 1) * s.frames * 1000) / s.rate).toFixed(1),
    load: Math.round((s.worst_us / ((1e6 * s.frames) / s.rate)) * 100), late: s.late }));
  const fault = $derived(s?.error.startsWith('The input device is unplugged') ? say('host_no_input')
    : s?.error.startsWith('The output device is unplugged') ? say('host_no_output') : s?.error ?? '');

  function why(e: unknown) {
    const code = errorText(e);
    return ['not_found', 'exists', 'read_only', 'path', 'too_many'].includes(code) ? say(`host_e_${code}` as TextKey) : code;
  }

  function took(x: State) {
    s = x;
    x.peaks.forEach((p, i) => (held[i] = Math.max(held[i] ?? 0, p)));
    if (++turns >= HOLD || !x.playing) {
      const on = held.map((p, i) => (p > SOUND ? `${i + 1} (${Math.round(db(p))} dB)` : '')).filter(Boolean);
      heard = on.join(', ') || (x.playing ? say('host_none') : '-');
      held = [];
      turns = 0;
    }
    if (x.cards !== listed) { listed = x.cards; void look(); }
  }
  async function look() { try { cards = await host('cards'); } catch { /* the old lists stay */ } }

  onMount(() => {
    let on = true;
    void (async () => {
      while (on) {
        if (studio.online && !document.hidden) try { took(await host<State>('state')); } catch (e) { silent = why(e); }        // asked again
        await new Promise((r) => setTimeout(r, POLL_MS));
      }
    })();
    window.addEventListener('focus', look);         // the sound server's devices change with no card doing so
    return () => { on = false; window.removeEventListener('focus', look); };
  });

  async function run(command: string) {
    try { const x = await host<State | null>(command); if (x) took(x); } catch (e) { studio.say(why(e), 'error'); }
  }
  const audio = (options: Record<string, string | number>) =>
    run(`audio ${Object.entries(options).map(([k, v]) => `${k}=${v}`).join('\t')}`);

  /** a slider sends its latest value, one at a time */
  const next = new Map<string, number>();
  let sending = false;
  async function gain(key: 'in_gain' | 'out_gain', value: number) {
    next.set(key, 10 ** (value / 20));
    if (sending) return;
    sending = true;
    while (next.size) { const all = Object.fromEntries(next); next.clear(); await audio(all); }
    sending = false;
  }

  /** the devices, with the chosen one also while it is away */
  function named(list: Card[], id: string) {
    const all = list.map((c) => ({ id: c.id, name: c.id === '' ? say('host_none') : c.id === 'pcm:default' ? say('host_default') : c.name }));
    return all.some((c) => c.id === id) ? all : [...all, { id, name: say('host_unplugged', { name: id }) }];
  }
  const outs = $derived.by(() => {
    if (!s) return [];
    const n = Math.max(s.outputs, s.out);
    const pairs = Array.from({ length: Math.floor(n / 2) }, (_, i) => ({ v: `${2 * i + 1}:0`, name: say('host_pair', { a: 2 * i + 1, b: 2 * i + 2 }) }));
    return [...pairs, ...Array.from({ length: n }, (_, i) => ({ v: `${i + 1}:1`, name: say('host_mono', { a: i + 1 }) }))];
  });

  /** what starts the program again: asked first, as unsaved edits go */
  async function again(command: string) {
    if (await studio.ask({ title: say('host_restart_title'), text: say('host_quit_text'),
      actions: [{ id: 'go', label: say('host_restart_go'), kind: 'primary' }, { id: 'cancel', label: t('common.cancel') }] }) !== 'go') return;
    try { await host(command); studio.say(say('host_restarting')); } catch (e) { studio.say(why(e), 'error'); }
  }
  const openStore = () => (pick = { title: say('host_open'), ext: '.bin', start: s!.store, mode: 'file',
    chosen: ([p]) => { if (p !== s!.store) void again(`store ${p}`); } });
  const factory = () => (pick = { title: say('host_factory'), ext: '.bin', start: '', mode: 'file', chosen: ([p]) => void again(`factory ${p}`) });
  const importPresets = () => (pick = { title: say('host_import'), ext: '.prst', start: '', mode: 'files', chosen: async (paths) => {
    const failed: string[] = [];
    busy = true;
    for (const p of paths) try { await host(`import ${p}`); } catch { failed.push(p.slice(p.lastIndexOf('/') + 1)); }
    busy = false;
    const done = paths.length - failed.length;
    if (failed.length) studio.say(say('host_not_imported', { done, failed: failed.length, names: failed.slice(0, 5).join(', ') }), 'error');
    else studio.say(say('host_imported', { done }));
    await studio.reloadList();
    await studio.reloadCatalogs([]);               // the preset that plays may be one of them
  } });
  const folder = (which: (typeof FOLDERS)[number]) => (pick = { title: say(`host_${which}`), ext: '-', start: s![which], mode: 'folder',
    chosen: ([p]) => void useFolder(which, p) });
  async function useFolder(which: string, path: string) {
    await run(`folder ${which} ${path}`);
    await new Promise((r) => setTimeout(r, 600));                 // the program reads it, then the menus are read again
    await studio.reloadCatalogs();
  }
  /** asks for another pedal: the first run's screen comes over (Setup.svelte) */
  async function run_setup(step: string) {
    try { await host(`setup ${step}`); } catch (e) { studio.say(why(e), 'error'); }
  }
  async function factoryReset() {
    if (await studio.ask({ title: say('host_reset'), text: say('host_reset_text', { pedal: s!.rate === 48000 ? 'GP-150 / 180' : 'Matribox II Pro' }),
      actions: [{ id: 'go', label: say('host_reset'), kind: 'danger' }, { id: 'cancel', label: t('common.cancel') }] }) !== 'go') return;
    try { await host('reset'); studio.say(say('host_restarting')); } catch (e) { studio.say(why(e), 'error'); }
  }
  async function quit() {
    if (await studio.ask({ title: say('host_quit'), text: say('host_quit_text'),
      actions: [{ id: 'go', label: say('host_quit_go'), kind: 'danger' }, { id: 'cancel', label: t('common.cancel') }] }) === 'go') await run('quit');
  }
</script>

{#snippet meter(name: string, peak: number)}
  <span>{name}</span>
  <div class="meter" role="meter" aria-label={name} aria-valuemin={FLOOR_DB} aria-valuemax={0} aria-valuenow={Math.round(db(peak))}>
    <i class:hot={peak >= 0.99} style:width="{level(peak)}%"></i>
  </div>
{/snippet}

{#snippet slider(key: 'in_gain' | 'out_gain', name: string, value: number)}
  <label for={key}>{name}</label>
  <div class="slider">
    <input id={key} type="range" min={-GAIN_DB} max={GAIN_DB} step="0.5" value={value > 0 ? 20 * Math.log10(value) : -GAIN_DB}
           oninput={(e) => gain(key, Number(e.currentTarget.value))} ondblclick={() => gain(key, 0)} />
    <output>{(value > 0 ? 20 * Math.log10(value) : -GAIN_DB).toFixed(1)} dB</output>
  </div>
{/snippet}

<div class="screen">
  <header class="tools">
    <h1>{wizard ? say('setup_audio') : say('host_tab')}</h1>
    {#if wizard}
      <button class="primary" onclick={wizard}>{s?.playing && chosen ? say('setup_play') : say('setup_skip')}</button>
    {:else}
      <div class="row">
        <button disabled={!studio.online} onclick={() => run_setup('switch')}>{say('setup_change')}</button>
        <button disabled={!studio.online} onclick={quit}>{say('host_quit')}</button>
      </div>
    {/if}
  </header>
  {#if s}
    <div class="cards">
      <section>
        <h2>{say('host_audio')}</h2>
        <div class="grid">
          <label for="in_dev">{say('host_in_dev')}</label>
          <select id="in_dev" value={s.card} onchange={(e) => audio({ card: e.currentTarget.value })}>
            {#each named(cards.inputs, s.card) as c (c.id)}<option value={c.id}>{c.name}</option>{/each}
          </select>
          <label for="in_ch">{say('host_in_ch')}</label>
          <select id="in_ch" value={s.in} onchange={(e) => audio({ in: e.currentTarget.value })}>
            {#each { length: Math.max(s.inputs, s.in) } as _, i}<option value={i + 1}>{i + 1}</option>{/each}
          </select>
          <label for="out_dev">{say('host_out_dev')}</label>
          <select id="out_dev" value={s.out_card} onchange={(e) => audio({ out_card: e.currentTarget.value })}>
            {#each named(cards.outputs, s.out_card) as c (c.id)}<option value={c.id}>{c.name}</option>{/each}
          </select>
          <label for="out_ch">{say('host_out_ch')}</label>
          <select id="out_ch" value="{s.out}:{s.out_mono}"
                  onchange={(e) => { const [out, mono] = e.currentTarget.value.split(':'); void audio({ out, out_mono: mono }); }}>
            {#each outs as o (o.v)}<option value={o.v}>{o.name}</option>{/each}
          </select>
          <label for="buffer">{say('host_buffer')}</label>
          <select id="buffer" value={s.periods} onchange={(e) => audio({ periods: e.currentTarget.value })}>
            {#each PERIODS as n (n)}<option value={n}>{say('host_samples', { n, frames: s.frames })}</option>{/each}
          </select>
          {@render slider('in_gain', say('host_in_gain'), s.in_gain)}
          {@render slider('out_gain', say('host_out_gain'), s.out_gain)}
          {@render meter(say('host_in'), s.in_peak)}
          {@render meter(say('host_out'), s.out_peak)}
        </div>
        <p>{say('host_signal', { list: heard })}</p>
        <div class="row">
          <button class="primary" disabled={!chosen || !!s.playing} onclick={() => run('run 1')}>{say('host_start')}</button>
          <button disabled={!s.playing} onclick={() => run('run 0')}>{say('host_stop')}</button>
          {#if s.card.startsWith('asio:') || s.out_card.startsWith('asio:')}
            <button disabled={!s.playing} onclick={() => run('panel')}>{say('host_panel')}</button>
          {/if}
        </div>
        <p role="status">{status}</p>
        {#if fault}<p class="error" role="alert">{fault}</p>{/if}
      </section>

      {#if !wizard}
      <div class="files">
        <section>
          <h2>{say('host_store')}</h2>
          <p>{say('host_store_note')}</p>
          <div class="path" title={s.store}>{s.store}</div>
          <div class="row">
            <button onclick={openStore}>{say('host_open')}</button>
            <button onclick={factoryReset}>{say('host_reset')}</button>
            {#if s.rate === 48000}
              <button disabled={busy} onclick={importPresets}>{say('host_import')}</button>
            {:else}
              <button onclick={factory}>{say('host_factory')}</button>
            {/if}
          </div>
        </section>
        <section>
          <h2>{say('host_folders')}</h2>
          <p>{say('host_folders_note')}</p>
          {#each FOLDERS as f (f)}
            <div class="folder">
              <span>{say(`host_${f}`)}</span>
              <div class="row">
                <div class="path" title={s[f]}>{s[f] || say('host_none')}</div>
                <button onclick={() => folder(f)}>{say('host_change')}</button>
                <button disabled={!s[f]} onclick={() => useFolder(f, '')}>{say('host_clear')}</button>
              </div>
            </div>
          {/each}
          <p>{say('host_found', { e: s.found[0], c: s.found[1], i: s.found[2], n: s.found[3] })}
            {#if s.skipped}{say('host_skipped', { n: s.skipped })}{/if}</p>
        </section>
      </div>
      {/if}
    </div>
  {:else if silent}
    <p class="error none" role="alert">{silent}</p>
  {/if}
</div>
{#if pick}<FilePicker {pick} close={() => (pick = null)} />{/if}

<style>
  .screen { flex: 1; min-width: 0; display: flex; flex-direction: column; }
  .tools { display: flex; align-items: center; justify-content: space-between; padding: 8px 20px 14px; }
  h1 { margin: 0; font: 600 26px/30px var(--f-display); }
  h2 { margin: 0; font: 600 20px/24px var(--f-display); }
  .cards { flex: 1; min-height: 0; overflow-y: auto; padding: 0 20px 20px; display: grid; gap: 14px; align-items: start;
           grid-template-columns: repeat(auto-fit, minmax(min(440px, 100%), 1fr)); }
  .files { display: grid; grid-template-columns: minmax(0, 1fr); gap: 14px; }
  section { min-width: 0; padding: 20px; border-radius: 16px; background: var(--deep); display: flex; flex-direction: column; gap: 14px; }
  .grid { display: grid; grid-template-columns: max-content minmax(0, 1fr); gap: 10px 16px; align-items: center; }
  .grid label, .grid span, .folder > span { font-size: 15px; color: var(--second); }
  select { width: 100%; min-width: 0; height: 36px; padding: 0 10px; border: 0; border-radius: 10px; background: var(--surface); color: var(--primary);
           font: 15px var(--f-body); }
  option { background: var(--surface); color: var(--primary); }
  .slider { display: flex; align-items: center; gap: 12px; height: 36px; }
  .slider input { flex: 1; min-width: 0; accent-color: var(--accent); }
  output { width: 64px; text-align: right; font-variant-numeric: tabular-nums; }
  .meter { height: 10px; border-radius: 5px; background: var(--surface); overflow: hidden; }
  .meter i { display: block; height: 100%; border-radius: 5px; background: var(--ok); }
  .meter i.hot { background: var(--error); }
  .row { display: flex; flex-wrap: wrap; align-items: center; gap: 10px; }
  .folder { display: grid; grid-template-columns: minmax(0, 1fr); gap: 6px; }
  .folder .row { flex-wrap: nowrap; }
  .path { flex: 1; min-width: 0; height: 36px; padding: 0 12px; border-radius: 10px; background: var(--sunk); font-size: 14px; line-height: 36px;
          overflow: hidden; white-space: nowrap; text-overflow: ellipsis; }
  button { flex: none; height: 36px; padding: 0 16px; border-radius: 18px; background: var(--surface); font: 600 15px/1 var(--f-display); }
  button:hover:not(:disabled) { background: var(--raised); }
  button.primary, button.primary:hover:not(:disabled) { background: var(--accent); color: var(--accent-ink); }
  button:disabled { opacity: 0.5; cursor: default; }
  p { margin: 0; font-size: 14px; line-height: 20px; color: var(--second); }
  .error { color: var(--error); }
  .none { margin: 24px; }
</style>
