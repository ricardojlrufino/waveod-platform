<!--
  A folder, a file or a new file's place chosen on the computer the program runs on: the program lists them
  (platform/desktop/host.c), as the browser's own dialog does not tell paths.
-->
<script module lang="ts">
  export interface Pick {
    title: string;
    /** the files listed; '-' = only folders */
    ext: string;
    start: string;
    /** 'folder': the folder shown; 'file': one; 'files': some; 'new': a name in the folder shown */
    mode: 'folder' | 'file' | 'files' | 'new';
    name?: string;
    chosen: (paths: string[]) => void;
  }
</script>

<script lang="ts">
  import { onMount } from 'svelte';
  import { t } from '$studio/lib/i18n.svelte';
  import { errorText } from '$studio/lib/api';
  import { studio } from '$studio/lib/store.svelte';
  import { say, type TextKey } from './texts.ts';

  interface List { path: string; folders: string[]; files: string[]; more: number }
  let { pick, close }: { pick: Pick; close: () => void } = $props();

  let at = $state<List | null>(null);
  let error = $state('');
  let marked = $state<string[]>([]);
  // svelte-ignore state_referenced_locally
  let name = $state(pick.name ?? '');
  let turn = 0;
  const base = $derived(at ? (at.path === '/' ? '/' : `${at.path}/`) : '');

  async function go(path: string) {
    const mine = ++turn;
    try {
      const list = JSON.parse(await studio.direct((b) => b.host!(`list ${pick.ext} ${path}`))) as List;
      if (mine !== turn) return;
      at = list;
      marked = [];
      error = '';
    } catch (e) {
      if (mine === turn) error = errorText(e) in { not_found: 1, path: 1, too_many: 1 } ? say(`host_e_${errorText(e)}` as TextKey) : errorText(e);
    }
  }
  onMount(() => void go(pick.start));

  function done(paths: string[]) {
    const { chosen } = pick;                          // gone once it is closed
    close();
    chosen(paths);
  }
  const up = () => go(at!.path.slice(0, at!.path.lastIndexOf('/')) || '/');
  const mark = (f: string) => (marked = marked.includes(f) ? marked.filter((x) => x !== f) : [...marked, f]);
  function create() {
    const file = name.trim();
    if (!file || file.includes('/')) return;
    done([base + (file.includes('.') ? file : `${file}${pick.ext}`)]);
  }
  function key(e: KeyboardEvent) { if (e.key === 'Escape') { e.stopPropagation(); close(); } }
  function focus(node: HTMLElement) { node.focus(); }
</script>

<div class="veil" role="presentation" onclick={close}></div>
<div class="sheet" role="dialog" aria-modal="true" aria-labelledby="pick-title" tabindex="-1" onkeydown={key} use:focus>
  <h3 id="pick-title">{pick.title}</h3>
  <div class="where">
    <button disabled={!at || at.path === '/'} onclick={up}>{say('host_up')}</button>
    <span title={at?.path}>{at?.path ?? pick.start}</span>
  </div>
  {#if error}<p class="error" role="alert">{error}</p>{/if}
  <div class="list">
    {#each at?.folders ?? [] as f (f)}
      <button class="folder" onclick={() => go(base + f)}>{f}/</button>
    {/each}
    {#each at?.files ?? [] as f (f)}
      {#if pick.mode === 'files'}
        <label><input type="checkbox" checked={marked.includes(f)} onchange={() => mark(f)} />{f}</label>
      {:else if pick.mode === 'file'}
        <button onclick={() => done([base + f])}>{f}</button>
      {:else}
        <span class="other">{f}</span>
      {/if}
    {/each}
    {#if at && !at.folders.length && !at.files.length}<span class="other">{say('host_empty')}</span>{/if}
    {#if at?.more}<span class="other">…</span>{/if}
  </div>
  <footer>
    {#if pick.mode === 'new'}
      <input class="name" aria-label={say('host_name')} placeholder={say('host_name')} bind:value={name} onkeydown={(e) => e.key === 'Enter' && create()} />
    {:else if pick.mode === 'files' && at?.files.length}
      <button onclick={() => (marked = marked.length === at!.files.length ? [] : [...at!.files])}>{say('host_all')}</button>
    {/if}
    <i></i>
    <button onclick={close}>{t('common.cancel')}</button>
    {#if pick.mode === 'folder'}
      <button class="primary" disabled={!at} onclick={() => done([at!.path])}>{say('host_use_folder')}</button>
    {:else if pick.mode === 'new'}
      <button class="primary" disabled={!at || !name.trim() || name.includes('/')} onclick={create}>{say('host_create')}</button>
    {:else if pick.mode === 'files'}
      <button class="primary" disabled={!marked.length} onclick={() => done(at!.files.filter((f) => marked.includes(f)).map((f) => base + f))}>{say('host_import_go', { n: marked.length })}</button>
    {/if}
  </footer>
</div>

<style>
  .veil { position: fixed; inset: 0; z-index: 60; background: var(--veil); }
  .sheet { position: fixed; z-index: 61; left: 50%; top: 48%; transform: translate(-50%, -50%); width: min(640px, calc(100vw - 48px));
           height: min(560px, calc(100vh - 80px)); display: flex; flex-direction: column; gap: 12px; padding: 22px;
           border-radius: 16px; background: var(--deep); box-shadow: var(--float-shadow); }
  .sheet:focus { outline: none; }
  h3 { margin: 0; font: 600 22px/1.2 var(--f-display); }
  .where { display: flex; align-items: center; gap: 12px; color: var(--second); }
  .where span { min-width: 0; overflow: hidden; white-space: nowrap; text-overflow: ellipsis; }
  .where button, footer button { height: 34px; padding: 0 16px; border-radius: 17px; background: var(--surface); font: 600 15px/1 var(--f-display); }
  .where button { flex: none; }
  button:disabled { opacity: 0.5; cursor: default; }
  .list { flex: 1; min-height: 0; overflow-y: auto; display: flex; flex-direction: column; padding: 6px; border-radius: 12px; background: var(--sunk); }
  .list > * { flex: none; display: flex; align-items: center; gap: 10px; min-height: 34px; padding: 4px 10px; border-radius: 8px;
              font-size: 15px; text-align: left; overflow-wrap: anywhere; }
  .list button:hover, .list label:hover { background: var(--surface); }
  .folder { font-weight: 600; }
  .other { color: var(--quiet); }
  footer { display: flex; align-items: center; gap: 10px; }
  footer i { flex: 1; }
  .name { width: 240px; height: 34px; padding: 0 12px; border: 0; border-radius: 10px; background: var(--surface); color: var(--primary); font: 15px var(--f-body); }
  footer .primary { background: var(--accent); color: var(--accent-ink); }
  .error { margin: 0; color: var(--error); }
</style>
