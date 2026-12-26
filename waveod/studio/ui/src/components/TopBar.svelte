<script lang="ts">
  import mark from '../assets/mark.png';
  import vfxArt from '../assets/vfx.svg?raw';
  import t3kMark from '../assets/tone3000/t3k-mark.svg';
  import Icon from './Icon.svelte';
  import type { IconName } from '../lib/menus';
  import { i18n, LANGUAGES, systemLang, t, type Choice, type MsgKey } from '../lib/i18n.svelte';
  import { studio, type Screen } from '../lib/store.svelte';
  import { t3k } from '../lib/t3k.svelte';
  import { ext } from '../lib/ext';
  import { updates } from '../lib/updates.svelte';
  import { look, THEMES, type Theme } from '../lib/theme.svelte';

  const THEME_NAMES: Record<Theme, MsgKey> = {
    dark: 'top.theme_dark', midnight: 'top.theme_midnight', carbon: 'top.theme_carbon', light: 'top.theme_light',
  };

  // the screens still in the classic app (python -m waveod_studio) while this one grows
  const TABS: { id: Screen; label: MsgKey; icon?: IconName; art?: string; ready: boolean }[] = [
    { id: 'grid', label: 'tab.grid', icon: 'chain', ready: true },
    { id: 'presets', label: 'tab.presets', icon: 'presets', ready: true },
    { id: 'effects', label: 'tab.effects', icon: 'grid', ready: true },
    { id: 'nam', label: 'tab.nam', icon: 'chip', ready: true },
    { id: 'irs', label: 'tab.irs', icon: 'bars', ready: true },
    { id: 'vfx', label: 'tab.vfx', art: vfxArt, ready: true },
    { id: 'drums', label: 'tab.drums', icon: 'drum', ready: true },
    { id: 'global', label: 'tab.global', icon: 'sliders', ready: true },
    { id: 'perf', label: 'tab.perf', icon: 'tuner', ready: true },
    { id: 'pedal', label: 'tab.pedal', icon: 'pedal', ready: true },
  ];
  /** waveod-desktop has TONE3000's flow: a capture or an IR, downloaded into its folder */
  async function tone3000() {
    const kind = await studio.ask({ title: 'TONE3000', text: t('t3k.which'),
      actions: [{ id: 'nam', label: t('tab.nam'), kind: 'primary' }, { id: 'ir', label: t('tab.irs') }] });
    if (kind !== 'nam' && kind !== 'ir') return;
    studio.show(kind === 'nam' ? 'nam' : 'irs');
    await t3k.begin(kind, () => undefined);
  }
  const DESKTOP: Screen[] = ['grid', 'presets', 'nam', 'irs', 'vfx'];
  const PEDAL: Screen[] = ['grid', 'presets', 'nam', 'irs', 'vfx'];                                    // what the GP-150 answers over MIDI
  const pedal = $derived(studio.link?.transport === 'midi');
  const tabs = $derived(pedal ? TABS.filter((tab) => PEDAL.includes(tab.id)) : studio.limited ? TABS.filter((tab) => DESKTOP.includes(tab.id)) : TABS.filter((tab) => tab.id !== 'vfx'));       // VFX files: waveod-desktop's
  const sysName = $derived(LANGUAGES.find((x) => x.code === systemLang())?.name ?? '');
  /** the language in two letters (pt-BR -> PT) */
  const short = $derived(i18n.lang.split('-')[0].toUpperCase());
  const langName = $derived(LANGUAGES.find((x) => x.code === i18n.lang)?.name ?? '');
</script>

<header class="top">
  <div class="brand" title="waveod Studio">
    <img src={mark} alt="waveod Studio" width="52" height="20" />
  </div>
  <nav aria-label={t('top.screens')}>
    {#each tabs as tab (tab.id)}
      <button class:current={tab.id === studio.screen} disabled={!tab.ready || !studio.everConnected}
              aria-label={t(tab.label)} aria-current={tab.id === studio.screen ? 'page' : undefined}
              onclick={() => tab.ready && studio.show(tab.id as Screen)}
              title={tab.ready ? '' : t('top.classic')}>
        {#if tab.art}
          <!-- a drawing that has the screen's name in it: no icon and no text beside it -->
          <span class="art">{@html tab.art}</span>
        {:else if tab.icon}
          <Icon name={tab.icon} size={24} stroke={1.8} />
          <span>{t(tab.label)}</span>
        {/if}
      </button>
    {/each}
    <!-- TONE3000, where the captures and IRs are found: on the desktop its catalog, else its site -->
    {#if studio.limited && !pedal}
      <button class="site" disabled={!studio.online} title="TONE3000" onclick={tone3000}>
        <img src={t3kMark} alt="TONE3000" />
      </button>
    {:else}
      <a class="site" href="https://www.tone3000.com/" target="_blank" rel="noopener noreferrer" title="TONE3000">
        <img src={t3kMark} alt="TONE3000" />
      </a>
    {/if}
    <!-- the program's own settings, last -->
    {#if ext.HostScreen && studio.link?.transport === 'desktop'}
      <button class:current={studio.screen === 'host'} disabled={!studio.everConnected} aria-current={studio.screen === 'host' ? 'page' : undefined}
              onclick={() => studio.show('host')}>
        <Icon name="sliders" size={24} stroke={1.8} />
        <span>{ext.hostLabel?.()}</span>
      </button>
    {/if}
  </nav>
  {#if updates.any && updates.release}
    <!-- a newer waveod on GitHub: its sheet (what changed, what here is older) -->
    <button class="upd" onclick={() => (updates.open = true)} title={t('upd.pill_title')}>
      <Icon name="download" size={15} stroke={2} />
      <span>{t('upd.pill', { version: updates.release.tag })}</span>
    </button>
  {/if}
  <hr />
  <!-- the theme, the pedal's four: a sun or a moon; the native list laid over it names them -->
  <label class="lang theme" title="{t('top.theme')}: {t(THEME_NAMES[look.theme])}">
    <Icon name={look.light ? 'sun' : 'moon'} size={16} stroke={2} />
    <select value={look.theme} aria-label={t('top.theme')} onchange={(e) => look.set(e.currentTarget.value as Theme)}>
      {#each THEMES as x (x)}<option value={x}>{t(THEME_NAMES[x])}</option>{/each}
    </select>
  </label>
  <!-- the language: the globe and two letters; the native list (a select laid over them) names them in full -->
  <label class="lang" title="{t('lang.label')}: {langName}">
    <Icon name="globe" size={16} stroke={2} />
    <span class="code">{short}</span>
    <select value={i18n.choice} aria-label={t('lang.label')} onchange={(e) => i18n.set(e.currentTarget.value as Choice)}>
      <option value="system">{t('lang.system', { name: sysName })}</option>
      {#each LANGUAGES as x (x.code)}<option value={x.code}>{x.name}</option>{/each}
    </select>
  </label>
</header>

<style>
  /* a rail down the window's left side: the mark, the screens one under another, the theme and the language at the foot */
  .top {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 8px;
    width: var(--rail);
    flex: none;
    padding: 18px 0 12px;
    background: var(--bg);
    border-right: 1px solid var(--raised);
  }
  .brand { display: flex; flex: none; margin-bottom: 14px; }
  nav { display: flex; flex-direction: column; align-items: center; gap: 4px; flex: 1; min-height: 0; width: 100%; overflow-y: auto; }
  nav button {
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 6px;
    flex: none;
    width: calc(var(--rail) - 16px);
    min-height: 64px;
    padding: 6px 2px;
    border-radius: 12px;
    font: 600 14px/1.1 var(--f-display);
    color: var(--second);
    text-align: center;
    overflow-wrap: anywhere;
    transition: background 0.15s, color 0.15s;
  }
  nav button:hover:not(:disabled) { color: var(--primary); background: var(--surface); }
  nav button:disabled { color: var(--faint); cursor: default; }
  nav button.current, nav button.current:hover { color: var(--primary); background: var(--picked); }
  .art { display: block; width: 39px; color: var(--primary); }
  .art :global(svg) { display: block; width: 100%; }
  nav button:disabled .art { opacity: 0.4; }
  .site { display: flex; align-items: center; justify-content: center; flex: none; width: calc(var(--rail) - 16px);
          min-height: 64px; border-radius: 12px; transition: background 0.15s; }
  .site:hover { background: var(--surface); }
  .site img { width: 39px; }
  hr { width: calc(var(--rail) - 28px); margin: 4px 0; border: 0; border-top: 1px solid var(--raised); }
  .upd {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 4px;
    flex: none;
    width: calc(var(--rail) - 16px);
    padding: 7px 2px;
    border-radius: 12px;
    background: var(--accent-bg);
    color: var(--accent);
    font: 600 12px/1.15 var(--f-display);
    text-align: center;
    transition: background 0.15s, color 0.15s;
  }
  .upd:hover { background: var(--accent); color: var(--on-fill); }
  .lang {
    position: relative;
    display: flex;
    align-items: center;
    gap: 7px;
    flex: none;
    height: 32px;
    padding: 0 12px;
    border-radius: 16px;
    background: var(--surface);
    color: var(--second);
    cursor: pointer;
    transition: color 0.15s, background 0.15s;
  }
  .lang:hover, .lang:focus-within { color: var(--primary); background: var(--raised); }
  .code { font: 600 14px/1 var(--f-display); color: var(--primary); }
  .theme { width: 36px; padding: 0; justify-content: center; }
  .lang select {
    position: absolute;
    inset: 0;
    width: 100%;
    opacity: 0;
    cursor: pointer;
    font: 500 12.5px var(--f-body);
    background: var(--bg);
    color: var(--text);
  }
</style>
