<!--
  waveod-desktop's effects imported from .vfx files (a marketplace's): the list, and a file going in. The program keeps
  them in imported/ inside its effects' folder.
-->
<script lang="ts">
  import { studio } from '../lib/store.svelte';
  import { errorText } from '../lib/api';
  import { menuInfo } from '../lib/menus';
  import { t } from '../lib/i18n.svelte';

  let busy = $state(false);
  const imported = $derived(Object.entries(studio.catalogs).flatMap(([menu, items]) =>
    items.filter((i) => i.kind === 'imported').map((item) => ({ menu: Number(menu), item }))));

  async function choose() {
    busy = true;
    try {
      const name = await studio.call((b) => b.importVfx?.() ?? Promise.resolve(null));
      if (name) {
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
    <button class="primary" disabled={busy || !studio.online} onclick={choose}>{t('vfx.import')}</button>
  </header>

  {#if !imported.length}
    <p class="note">{t('vfx.none')}</p>
  {:else}
    <ul>
      {#each imported as x (x.menu + ':' + x.item.id)}
        <li style:--c={menuInfo(x.menu).color}>
          <span class="nm">{x.item.name}</span>
          <span class="menu">{menuInfo(x.menu).name}</span>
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
  .primary:disabled { opacity: 0.5; cursor: default; }
  .note { margin: 24px; color: var(--second); }
  ul { margin: 0; padding: 0 20px 20px; list-style: none; overflow: auto; }
  li { display: flex; gap: 14px; align-items: baseline; padding: 10px 4px; border-bottom: 1px solid #ffffff14; }
  .nm { flex: 1; }
  .menu { color: var(--c); font: 600 14px/1 var(--f-display); }
</style>
