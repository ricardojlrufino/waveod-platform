import { mount } from 'svelte';
import { ext } from '$studio/lib/ext';
import { desktopBackend, emulatorBackend, midiBackend } from './backend.ts';
import Connect from './Connect.svelte';
import HostScreen from './HostScreen.svelte';
import Setup from './Setup.svelte';
import { say } from './texts.ts';
import VfxScreen from './VfxScreen.svelte';

/** the GP-150 pedal over Web MIDI (?midi=NAME: another port); ?ws=URL, or the build waveod-desktop serves: the editor's
 *  WebSocket; without a pedal, ?demo: waveOD's demonstration, ?demo=URL: the emulated GP-150 */
ext.connect = async () => {
  const q = new URLSearchParams(location.search);
  const demo = q.get('demo');
  if (demo?.startsWith('ws://')) return emulatorBackend(demo);
  if (demo !== null) return new (await import('$studio/lib/demo')).DemoBackend();
  const midi = q.get('midi');
  const ws = q.get('ws') ?? (import.meta.env.MODE === 'desktop' ? 'ws://127.0.0.1:8765/' : null);
  return ws && midi === null ? desktopBackend(ws) : midiBackend(midi ?? '');
};
ext.VfxScreen = VfxScreen;
ext.HostScreen = HostScreen;
ext.hostLabel = () => say('host_menu');
// the program's first run, over the editor
if (import.meta.env.MODE === 'desktop') mount(Setup, { target: document.body });
// the choice of a connection, except where the address or the program already made it
if (import.meta.env.MODE !== 'desktop' && !new URLSearchParams(location.search).has('demo')) ext.Connect = Connect;
