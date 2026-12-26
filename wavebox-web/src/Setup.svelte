<!--
  waveod-desktop's first run, over the editor: which pedal, the GP-150's effects, the sound card. The program says which
  step is left (platform/desktop/setup.c); it also asks for the first one again to change pedals later.
-->
<script lang="ts">
  import { onMount } from 'svelte';
  import { studio } from '$studio/lib/store.svelte';
  import { errorText } from '$studio/lib/api';
  import { t } from '$studio/lib/i18n.svelte';
  import FilePicker, { type Pick } from './FilePicker.svelte';
  import HostScreen from './HostScreen.svelte';
  import { say } from './texts.ts';

  interface Effects { state: 'downloading' | 'done' | 'error'; done?: number; total?: number; error?: string }
  interface Setup { step: '' | 'pedal' | 'switch' | 'audio'; rate: number; effects: Effects | null }

  const PEDALS = [{ id: 'matribox', name: 'Matribox II Pro', note: '44.1 kHz', image: 'pedals/matribox.webp' }, { id: 'gp150', name: 'Valeton GP-150 / 180', note: '48 kHz', image: 'pedals/gp150.webp' }];

  let s = $state<Setup | null>(null);
  let getting = $state(false);                  // the effects are being got
  let waiting = $state(false);                  // the program is starting again with another store
  let pick = $state<Pick | null>(null);
  let why = $state('');

  const host = async <T,>(command: string) => {
    const line = await studio.direct((b) => b.host!(command));
    return (line ? JSON.parse(line) : null) as T;
  };
  const percent = $derived(s?.effects?.total ? Math.round((100 * (s.effects.done ?? 0)) / s.effects.total) : 0);
  const current = $derived(s ? (s.rate === 48000 ? 'gp150' : 'matribox') : '');

  async function look() {
    const x = await host<Setup>('setup');
    s = x;
    if (waiting && x.step !== 'pedal' && x.step !== 'switch') {
      waiting = false;
      await studio.reloadList();
      await studio.reloadCatalogs();
    }
    if (getting && x.effects?.state === 'done') { getting = false; await choose('gp150'); }
  }

  onMount(() => {
    let on = true;
    void (async () => {
      while (on) {
        // a program without these commands (a wavebox) has no first run
        if (studio.online) try { await look(); } catch { /* asked again */ }
        await new Promise((r) => setTimeout(r, s?.step || waiting ? 300 : 1500));
      }
    })();
    return () => { on = false; };
  });

  async function choose(pedal: string) {
    why = '';
    try {
      const rate = pedal === 'gp150' ? 48000 : 44100;
      await host(`pedal ${pedal}`);
      waiting = rate !== s?.rate;
      await look();
    } catch (e) {
      const code = errorText(e);
      if (code === 'effects') await effects('');
      else why = code;
    }
  }
  async function effects(zip: string) {
    why = '';
    s = s && { ...s, effects: null };
    try { await host(`effects ${zip}`); getting = true; } catch (e) { why = errorText(e); }
  }
  const local = () => (pick = { title: say('setup_zip'), ext: '.zip', start: '', mode: 'file', chosen: ([p]) => void effects(p) });
  async function step(to: string) {
    getting = false;
    try { await host(`setup ${to}`); await look(); } catch (e) { why = errorText(e); }
  }
  const failed = $derived(s?.effects?.state === 'error' ? (s.effects.error === 'checksum' ? say('setup_checksum') : s.effects.error ?? '') : '');
</script>

{#if s?.step || waiting}
  <div class="over" role="dialog" aria-modal="true" aria-label={say('setup_title')}>
    {#if s?.step === 'audio' && !waiting}
      <div class="audio">
        <HostScreen wizard={() => step('done')} />
      </div>
    {:else if waiting}
      <p class="middle" role="status">{say('host_restarting')}</p>
    {:else if getting}
      <div class="middle">
        <h1>{say('setup_preparing')}</h1>
        <p role="status">{say('setup_downloading', { percent })}</p>
        <div class="bar" role="progressbar" aria-valuenow={percent} aria-valuemin="0" aria-valuemax="100"><i style:width="{percent}%"></i></div>
        {#if failed}<p class="error" role="alert">{failed}</p>{/if}
        <div class="row">
          <button onclick={() => (getting = false)}>{say('setup_back')}</button>
          {#if failed}<button class="primary" onclick={() => effects('')}>{say('setup_retry')}</button>{/if}
          <button onclick={local}>{say('setup_zip')}</button>
        </div>
      </div>
    {:else}
      <div class="middle">
        <h1>{say('setup_title')}</h1>
        <div class="pedals">
          {#each PEDALS as p (p.id)}
            <button class="pedal" class:on={s?.step === 'switch' && current === p.id} onclick={() => choose(p.id)}>
              <img src={p.image} alt="" width="800" height="560" />
              <b>{p.name}</b><span>{p.note}</span>
            </button>
          {/each}
        </div>
        <p>{say('setup_note')}</p>
        {#if why}<p class="error" role="alert">{why}</p>{/if}
        {#if s?.step === 'switch'}<button onclick={() => step('done')}>{t('common.cancel')}</button>{/if}
      </div>
    {/if}
  </div>
{/if}
{#if pick}<div class="picker"><FilePicker {pick} close={() => (pick = null)} /></div>{/if}

<style>
  .over { position: fixed; inset: 0; z-index: 40; display: flex; background: var(--ground, var(--deep, #111)); color: var(--primary); font-family: var(--f-body); }
  .middle { margin: auto; max-width: 720px; padding: 24px; display: flex; flex-direction: column; align-items: center; gap: 20px; text-align: center; }
  .audio { flex: 1; min-width: 0; display: flex; max-width: 640px; margin: 0 auto; }
  .picker { position: relative; z-index: 50; }
  h1 { margin: 0; font: 600 26px/30px var(--f-display); }
  p { margin: 0; font-size: 15px; line-height: 1.5; color: var(--second); }
  .pedals { display: flex; flex-wrap: wrap; justify-content: center; gap: 16px; }
  .pedal { width: 320px; display: flex; flex-direction: column; align-items: center; gap: 8px; padding: 0 0 16px; overflow: hidden;
           border: 2px solid transparent; border-radius: 16px; background: #0d0f13; color: #f2f2f2; }
  .pedal:hover { border-color: var(--accent); }
  .pedal img { display: block; width: 100%; height: auto; }
  .pedal.on { border-color: var(--accent); }
  .pedal b { font: 600 22px var(--f-display); }
  .pedal span { font-size: 14px; color: #9a9a9e; }
  .bar { width: 100%; height: 10px; border-radius: 5px; background: var(--surface); overflow: hidden; }
  .bar i { display: block; height: 100%; background: var(--accent); }
  .row { display: flex; flex-wrap: wrap; justify-content: center; gap: 10px; }
  button { font: 600 15px/1 var(--f-display); }
  button:not(.pedal) { height: 36px; padding: 0 18px; border-radius: 18px; background: var(--surface); color: var(--primary); }
  button.primary { background: var(--accent); color: var(--accent-ink); }
  .error { color: var(--error); }
</style>
