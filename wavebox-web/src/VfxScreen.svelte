<!--
  The effects imported from .vfx files (a marketplace's): the list, a file going in, and the way to the marketplace.
  waveod-desktop keeps them in imported/ inside its effects' folder, the GP-150 in its slots.
-->
<script lang="ts">
  import { studio } from '$studio/lib/store.svelte';
  import { errorText } from '$studio/lib/api';
  import { menuInfo } from '$studio/lib/menus';
  import { market } from './market.svelte.ts';
  import { hub } from './hub.svelte.ts';
  import { onMount } from 'svelte';
  import { t } from '$studio/lib/i18n.svelte';
  import { VFX_BLOCKS, type PedalVfx } from './proto/vfx.ts';

  let busy = $state(false);
  const imported = $derived(Object.entries(studio.catalogs).flatMap(([menu, items]) =>
    items.filter((i) => i.kind === 'imported').map((item) => ({ menu: Number(menu), item }))));

  // the GP-150 pedal keeps the effects in slots, and restarts to list a new one
  const pedal = $derived(studio.link?.transport === 'midi');
  const usb = $derived(pedal && !studio.link?.wire);      // the only one the marketplace reaches: not the emulated one
  let slots = $state<PedalVfx[]>([]);
  $effect(() => {
    if (pedal && studio.online && !busy)
      void studio.call((b) => b.vfxInstalled!()).then((x) => (slots = x ?? slots)).catch((e) => studio.say(errorText(e), 'error'));
  });

  onMount(() => void hub.load());

  async function choose() {
    if (pedal && studio.rig?.dirty && await studio.ask({
      title: t('vfx.restart_title'), text: t('vfx.restart_text'),
      actions: [{ id: 'go', label: t('vfx.restart_go'), kind: 'danger' }, { id: 'cancel', label: t('common.cancel') }],
    }) !== 'go') return;
    busy = true;
    try {
      const name = await studio.call((b) => b.importVfx?.() ?? Promise.resolve(null));
      if (name && pedal) {
        studio.say(t('vfx.restarting', { name }));
      } else if (name) {
        await studio.reloadCatalogs();
        studio.say(t('vfx.done', { name }));
      }
    } catch (e) {
      studio.say(errorText(e), 'error');
    } finally {
      busy = false;
    }
  }
</script>

<div class="screen">
  <header class="tools">
    <div class="title">
      <h1>VFX</h1>
      <span class="sub">{t('vfx.sub')}</span>
    </div>
    <button class="other" disabled={busy || !studio.online} onclick={choose}>{t('vfx.import')}</button>
    {#if usb || !pedal}
      <button class="primary" disabled={!studio.online} onclick={() => (usb ? market.browsePedal() : market.browse())}>{t('vfx.browse')}</button>
    {/if}
  </header>

  {#if pedal}
    <p class="note">{t('vfx.restart_note')}</p>
    <ul>
      {#each slots as x (x.block + ':' + x.id)}
        <li>
          <div class="info">
            <div class="head">
              <span class="slot">{VFX_BLOCKS[x.block]?.toUpperCase()}</span>
              <h2>{x.name}</h2>
            </div>
            <span class="by">slot {x.slots.join(', ')}</span>
            {#if !x.complete}<p>{t('vfx.incomplete')}</p>{/if}
          </div>
        </li>
      {/each}
    </ul>
  {:else if !imported.length}
    <p class="note">{t('vfx.none')}</p>
  {:else}
    <ul>
      {#each imported as x (x.menu + ':' + x.item.id)}
        {@const e = hub.of(x.menu, x.item)}
        <li style:--c={menuInfo(x.menu).color}>
          <div class="pic">
            {#if e?.cover}
              <img src={e.cover} alt="" loading="lazy" onerror={(ev) => ((ev.currentTarget as HTMLImageElement).style.display = 'none')} />
            {/if}
            <svg viewBox="0 0 60 84" aria-hidden="true">
              <rect x="3" y="3" width="54" height="78" rx="9" />
              <circle cx="19" cy="20" r="6" /><circle cx="41" cy="20" r="6" />
              <circle class="led" cx="30" cy="46" r="2.5" /><circle cx="30" cy="65" r="9" />
            </svg>
          </div>
          <div class="info">
            <div class="head">
              <span class="slot">{e?.slot ?? menuInfo(x.menu).name}</span>
              <h2>{x.item.name}</h2>
            </div>
            <span class="badge">{t('browser.imported')}</span>
            {#if e}
              <span class="by">{t('vfx.by', { author: e.author })}{e.license ? ` · open source (${e.license})` : ''}</span>
              <p>{e.description}</p>
              <div class="chips">
                {#each e.knobs as k}<span>{k}</span>{/each}
                {#if e.dsp !== null}<span class="dsp">DSP: {e.dsp}/100</span>{/if}
              </div>
            {/if}
          </div>
        </li>
      {/each}
    </ul>
  {/if}
</div>

<style>
  .screen { flex: 1; min-width: 0; display: flex; flex-direction: column; }
  .tools { display: flex; align-items: center; gap: 12px; padding: 8px 20px 14px; }
  .title { display: flex; align-items: baseline; gap: 14px; flex: 1; min-width: 0; }
  h1 { margin: 0; font: 600 26px/30px var(--f-display); }
  .sub { font-size: 14px; color: var(--quiet); }
  .primary { height: 36px; padding: 0 18px; border: 0; border-radius: 18px; background: var(--accent); color: #111;
             font: 600 15px/1 var(--f-display); cursor: pointer; }
  .other { height: 36px; padding: 0 18px; border: 0; border-radius: 18px; background: var(--surface); color: var(--primary);
           font: 600 15px/1 var(--f-display); cursor: pointer; }
  .primary:disabled, .other:disabled { opacity: 0.5; cursor: default; }
  .note { margin: 24px; color: var(--second); }
  ul { margin: 0; padding: 0 20px 20px; list-style: none; overflow: auto; display: grid; gap: 14px; align-content: start;
       grid-template-columns: repeat(auto-fill, minmax(min(360px, 100%), 1fr)); }
  li { display: flex; gap: 16px; padding: 16px; border: 1px solid #8884; border-radius: 14px; background: var(--surface); }
  li:hover { border-color: var(--c); }
  .pic { position: relative; flex: none; width: 128px; height: 200px; padding: 4px; border-radius: 10px; background: #0b0f17; }
  .pic img { position: relative; z-index: 1; width: 100%; height: 100%; object-fit: contain; border-radius: 8px; background: #0b0f17; }
  .pic svg { position: absolute; inset: 24px 20px; width: calc(100% - 40px); height: calc(100% - 48px); fill: none;
             stroke: var(--c); stroke-width: 2; }
  .led { fill: var(--c); }
  .info { min-width: 0; display: flex; flex-direction: column; align-items: flex-start; gap: 6px; }
  .head { display: flex; align-items: center; gap: 8px; }
  h2 { margin: 0; font: 600 20px/24px var(--f-display); }
  .slot { padding: 3px 8px; border: 1px solid var(--c); border-radius: 5px; background: #0b0f17; color: var(--c);
          font: 700 12px/1 var(--f-display); }
  .badge { padding: 2px 8px; border: 1px solid #80cd8255; border-radius: 5px; color: #4caf6a; font: 600 11px/16px var(--f-display);
           text-transform: uppercase; }
  .by { font-size: 12px; color: var(--quiet); }
  p { margin: 0; font-size: 13px; line-height: 18px; color: var(--second); display: -webkit-box; -webkit-box-orient: vertical;
      -webkit-line-clamp: 4; line-clamp: 4; overflow: hidden; }
  .chips { display: flex; flex-wrap: wrap; gap: 6px; }
  .chips span { padding: 3px 8px; border: 1px solid #8884; border-radius: 5px; font-size: 11px; }
  .chips .dsp { border-color: var(--c); color: var(--c); font-weight: 700; }
</style>
