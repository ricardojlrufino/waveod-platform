// The VFX marketplace from the VFX page: the store itself, in a browser tab. With waveod-desktop, what the person installs there is
// sent to the program (platform/desktop/market_helper.py); this page hears of it and reads the catalogs again. With the GP-150 on
// USB the store writes to the pedal by itself, over Web MIDI, and restarts it: this page connects again and lists the effects.
import { errorText } from '$studio/lib/api';
import { t } from '$studio/lib/i18n.svelte';
import { studio } from '$studio/lib/store.svelte';
import type { MarketAnswer } from './backend.ts';

const FOR_PEDAL = 'https://tonefx-hub.com/#/?pedal=GP-150';       // the store with that pedal chosen

const wait = (ms: number) => new Promise((r) => setTimeout(r, ms));

class Market {
  private seq = Date.now() % 1000000;

  /** the answer to `seq`, if it has come */
  private async answer(seq: number): Promise<MarketAnswer | null> {
    const a = await studio.direct((b) => b.marketState!());
    return a && a.seq === seq ? a : null;
  }

  browsePedal() { window.open(FOR_PEDAL, '_blank', 'noopener'); }

  async browse() {
    const tab = window.open('', '_blank');                                 // at once: still the user's click
    if (!tab) { studio.say(t('vfx.popup'), 'error'); return; }
    const seq = ++this.seq;
    try {
      await studio.direct((b) => b.marketCommand!('open', seq));
      let opened = false, done = 0, left = 6;
      // while the tab is open, and a few turns more for an effect still on its way
      for (let k = 0; seq === this.seq && (tab.closed ? left-- > 0 : true); k++) {
        await wait(opened ? 1000 : 250);
        const a = await this.answer(seq);
        if (!a) { if (!opened && k > 40) throw new Error(t('market.no_answer')); continue; }
        if (a.url && !opened) { opened = true; tab.opener = null; tab.location.href = a.url; }
        else if (a.error && !a.n) throw new Error(t('market.failed', { error: a.error }));
        if (!a.n || a.n === done) continue;
        done = a.n;
        if (a.error) { studio.say(a.error === 'no_build' ? t('market.no_build') : t('market.failed', { error: a.error }), 'error'); continue; }
        await wait(400);                                                  // the program reads its folders again
        await studio.reloadCatalogs();
        studio.say(t('vfx.done', { name: a.name ?? '' }));
      }
    } catch (e) {
      tab.close();
      studio.say(errorText(e), 'error');
    }
  }
}

export const market = new Market();
