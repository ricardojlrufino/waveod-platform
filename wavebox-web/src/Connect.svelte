<!--
  No pedal yet, or not any more: over what to reach it (USB, Bluetooth, WebSocket), and what each one needs. USB and WebSocket are
  looked for by themselves (backend.ts); Bluetooth starts from the browser's list, which only a click may open.
-->
<script lang="ts">
  import { studio } from '$studio/lib/store.svelte';
  import { t } from '$studio/lib/i18n.svelte';
  import { wsAddress, WS_PORT } from './transport/websocket.ts';
  import { TransportError } from './transport/types.ts';
  import { say, type TextKey } from './texts.ts';
  import { connectBluetooth } from './backend.ts';

  let { overlay }: { overlay: boolean } = $props();

  type Way = 'usb' | 'ble' | 'ws';
  const WAYS: { id: Way; name: string }[] = [{ id: 'usb', name: 'USB' }, { id: 'ble', name: 'Bluetooth' }, { id: 'ws', name: 'WebSocket' }];
  const KEPT = 'wavebox.ws';
  /** what the browser says this page's address is, to a WebSocket; a file has none */
  const origin = location.protocol === 'file:' ? 'null' : location.origin;
  const local = ['localhost', '127.0.0.1', '[::1]'].includes(location.hostname);     // the pages waveod-desktop lets in by itself
  const asked = new URLSearchParams(location.search).get('ws');

  /** the way in use: the one that is being tried now */
  const now = $derived<Way>(studio.link?.wire === 'Bluetooth' ? 'ble' : studio.link?.transport === 'desktop' ? 'ws' : 'usb');
  let shown = $state<Way>(studio.link?.wire === 'Bluetooth' ? 'ble' : asked !== null ? 'ws' : 'usb');
  let busy = $state(false);
  let picked = $state('');                    // why the browser's list gave no pedal
  let address = $state(asked ?? localStorage.getItem(KEPT) ?? `127.0.0.1:${WS_PORT}`);
  let bad = $state(false);

  // on https the browser asks before it lets a page reach this computer or the network
  const FAULTS: Record<Way, Record<string, TextKey>> = {
    usb: { insecure: 'insecure', unsupported: 'usb_unsupported', denied: 'usb_denied', busy: 'usb_busy', silent: 'usb_silent' },
    ble: { insecure: 'insecure', unsupported: 'ble_unsupported', denied: 'ble_failed', unreachable: 'ble_failed', silent: 'ble_silent', failed: 'ble_failed' },
    ws: { unreachable: location.protocol === 'https:' ? 'ws_https' : 'ws_failed', silent: 'ws_silent', failed: 'ws_failed' },
  };
  /** what went wrong and a person can do something about; just not being there is what the screen says already */
  const fault = $derived.by(() => {
    const key = shown === 'ble' && picked ? FAULTS.ble[picked] : shown === now ? FAULTS[now][studio.link?.code ?? ''] : undefined;
    return key ? say(key, { where: asked ?? '' }) : '';
  });

  /** the page again, with this connection in its address */
  function go(ws: string | null) {
    const q = new URLSearchParams(location.search);
    for (const k of ['ws', 'midi']) q.delete(k);
    const rest = [q.toString(), ws && 'ws=' + ws.replace(/[&#+%]/g, encodeURIComponent)].filter(Boolean).join('&');
    location.assign(location.pathname + (rest ? '?' + rest : ''));
  }
  function choose(way: Way) {
    shown = way;
    if (way === 'usb' && now !== 'usb') go(null);
  }
  function openWs(e: SubmitEvent) {
    e.preventDefault();
    const url = wsAddress(address);
    bad = !url;
    if (!url) return;
    localStorage.setItem(KEPT, address.trim());
    go(url);
  }
  async function retry() {
    busy = true;
    await studio.retryLink();
    busy = false;
  }
  async function pick() {
    busy = true;
    picked = '';
    try {
      await connectBluetooth();
    } catch (e) {
      picked = e instanceof TransportError ? e.code : 'failed';
    } finally {
      busy = false;
    }
  }
</script>

<p class="lead">{shown === 'ble' ? say('ble_lead') : shown === 'ws' ? say('ws_lead') : overlay ? t('connect.lost_lead') : t('connect.wait_lead')}</p>

<div class="ways" class:overlay role="radiogroup" aria-label={say('ways')}>
  {#each WAYS as w (w.id)}
    <button role="radio" aria-checked={shown === w.id} class:on={shown === w.id} onclick={() => choose(w.id)}>{w.name}</button>
  {/each}
</div>

<ol class="steps" class:overlay class:any={shown === 'ws'}>
  {#if shown === 'usb'}
    <li><b>{t('connect.power_b')}</b> {t('connect.power')}</li>
    <li><b>{t('connect.usb_b')}</b> {t('connect.usb')}</li>
    <li><b>{t('connect.close_b')}</b> {t('connect.close')}</li>
  {:else if shown === 'ble'}
    <li><b>{t('connect.power_b')}</b> {t('connect.power')}</li>
    <li><b>{say('ble_on_b')}</b> {say('ble_on')}</li>
    <li><b>{say('ble_pick_b')}</b> {say('ble_pick')}</li>
  {:else}
    <li><b>waveod-desktop:</b> {#if local}{say('ws_desktop')}{:else}{say('ws_box')} <code>--ws-origin {origin}</code>{/if}</li>
    <li><b>wavebox:</b> {say('ws_box')} <code>--ws 0.0.0.0:{WS_PORT} --ws-origin {origin}</code></li>
  {/if}
</ol>

{#if shown === 'ws'}
  <form class="go" class:overlay onsubmit={openWs}>
    <input bind:value={address} oninput={() => (bad = false)} aria-label={say('ws_address')} aria-invalid={bad} spellcheck="false" autocapitalize="off" autocomplete="off" />
    <button class="main">{say('ws_go')}</button>
  </form>
{:else if shown === 'ble'}
  <button class="main" disabled={busy} onclick={pick}>{busy ? say('ble_busy') : say('ble_choose')}</button>
{:else}
  <button class="again" class:overlay disabled={busy} onclick={retry}>{t('connect.retry')}</button>
{/if}
<p class="fault" role="alert">{bad ? say('ws_bad') : fault}</p>

<style>
  .lead { margin: 0 auto 20px; max-width: 470px; color: var(--second); font-size: 15px; line-height: 1.5; }
  .ways { display: inline-flex; gap: 2px; padding: 3px; margin: 0 auto 20px; border-radius: 18px; background: var(--surface); }
  .ways button { height: 30px; padding: 0 16px; border-radius: 15px; font: 600 15px/1 var(--f-display); color: var(--second);
                 transition: background 0.15s, color 0.15s; }
  .ways button:hover:not(.on) { color: var(--primary); }
  .ways button.on { background: var(--picked); color: var(--primary); }
  .ways.overlay { background: var(--sunk); }
  .steps { list-style: none; counter-reset: s; margin: 0 auto 20px; padding: 0; max-width: 460px; text-align: left; }
  .steps li { counter-increment: s; position: relative; padding: 12px 0 12px 36px; border-top: 1px solid var(--surface);
              font-size: 15px; line-height: 1.45; color: var(--second); }
  .steps li::before { content: counter(s); position: absolute; left: 0; top: 12px; width: 24px; height: 24px; display: grid;
                      place-items: center; border-radius: 50%; background: var(--surface); font: 600 13px var(--f-display); color: var(--second); }
  .steps.any li { padding-left: 0; }                 /* one or the other, not steps */
  .steps.any li::before { content: none; }
  .steps.overlay li { border-top-color: var(--raised); }
  .steps.overlay li::before { background: var(--raised); }
  b { font-weight: 600; color: var(--primary); }
  code { font: 13px/1.6 ui-monospace, monospace; color: var(--primary); overflow-wrap: anywhere; user-select: all; }
  .go { display: flex; gap: 8px; max-width: 460px; margin: 0 auto; }
  input { flex: 1; min-width: 0; height: 36px; padding: 0 16px; border: 1px solid transparent; border-radius: 18px; background: var(--surface);
          color: var(--primary); font: 500 15px var(--f-display); }
  .overlay input { background: var(--sunk); }
  input:focus { outline: none; border-color: var(--accent); }
  input[aria-invalid='true'] { border-color: var(--error); }
  .main { height: 36px; padding: 0 18px; border-radius: 18px; background: var(--accent); color: var(--on-fill); font: 600 15px/1 var(--f-display); }
  .main:hover:not(:disabled) { background: var(--accent-hover); }
  .main:disabled { opacity: 0.6; cursor: default; }
  .again { height: 36px; padding: 0 18px; border-radius: 18px; background: var(--surface); color: var(--primary); font: 600 15px/1 var(--f-display); }
  .again.overlay { background: var(--raised); }
  .again:hover:not(:disabled) { background: var(--picked); }
  .again:disabled { opacity: 0.6; cursor: default; }
  .fault { min-height: 21px; margin: 14px auto 0; max-width: 460px; font-size: 14px; line-height: 1.5; color: var(--problem); }
</style>
