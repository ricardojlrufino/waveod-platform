// Web MIDI with SysEx: the pedal's USB MIDI port (QME-200 and GP-150). Chrome, Edge and Opera; not Safari or Firefox.
import { TransportError, type Transport } from './types.ts';

export interface MidiPick { input: MIDIInput; output: MIDIOutput }

/** the pedal's pair of ports among the ones the browser lists: by name, or the first pair when only one pedal is there */
export function pickPorts(access: MIDIAccess, want?: RegExp): MidiPick {
  const match = (p: MIDIPort) => !want || want.test(p.name ?? '');
  const ports = <T extends MIDIPort>(m: ReadonlyMap<string, T>) => Array.from(m.values());
  const input = ports(access.inputs as ReadonlyMap<string, MIDIInput>).find(match);
  const output = ports(access.outputs as ReadonlyMap<string, MIDIOutput>).find(match);
  if (!input || !output) throw new TransportError(want ? `no MIDI port named ${want}` : 'no MIDI port', 'none');
  return { input, output };
}

export async function openMidi(want?: RegExp): Promise<Transport> {
  if (!window.isSecureContext) throw new TransportError('Web MIDI needs localhost or https', 'insecure');
  if (!navigator.requestMIDIAccess) throw new TransportError('this browser has no Web MIDI', 'unsupported');
  const access = await navigator.requestMIDIAccess({ sysex: true }).catch((e) => { throw new TransportError(String(e?.message ?? e), 'denied'); });
  const { input, output } = pickPorts(access, want);
  await Promise.all([input.open(), output.open()]).catch((e) => { throw new TransportError(String(e?.message ?? e), 'busy'); });

  const listeners = new Set<(p: Uint8Array) => void>();
  const closers = new Set<(r: string) => void>();
  let closed = false;
  // a SysEx may reach the page in pieces: Web MIDI gives whole messages, but be ready for a cut one
  let pending: number[] | null = null;
  input.onmidimessage = (e) => {
    const d = e.data;
    if (!d) return;
    if (pending || d[0] === 0xf0) {
      pending = (pending ?? []).concat(Array.from(d));
      if (pending[pending.length - 1] === 0xf7) {
        const whole = Uint8Array.from(pending);
        pending = null;
        listeners.forEach((l) => l(whole));
      }
    }
  };
  access.onstatechange = (e) => {
    const p = e.port;
    if (!closed && p && (p.id === input.id || p.id === output.id) && p.state === 'disconnected') {
      closed = true;
      closers.forEach((c) => c('the MIDI port went away'));
    }
  };
  return {
    kind: 'midi',
    label: input.name ?? 'MIDI',
    async send(packet) { output.send(Array.from(packet)); },
    onPacket(l) { listeners.add(l); return () => listeners.delete(l); },
    onClose(l) { closers.add(l); return () => closers.delete(l); },
    async close() { closed = true; input.onmidimessage = null; await Promise.allSettled([input.close(), output.close()]); },
  };
}
