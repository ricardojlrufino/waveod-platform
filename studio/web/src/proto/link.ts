// The request / answer round trip of the editor protocol over any Transport (htmidi.py's transact, and Pedal.request).
// One request is in flight at a time: the pedal answers in order and its notifications carry other commands, which are skipped.
import type { Transport } from '../transport/types.ts';
import { FLAG_DATA, FLAG_NAK, FLAG_REQ, Reassembler, message, packets } from './sysex.ts';

export class PedalError extends Error {}
/** the pedal answers nothing in the group: it runs another firmware, or is not there */
export class NotWaveod extends PedalError {}
export class Cancelled extends PedalError {}

export interface RequestOptions {
  timeoutMs?: number;
  /** only for requests that change nothing: a second try after a timeout must not do anything twice */
  retries?: number;
  /** the packets' flag: FLAG_REQ (the default), or FLAG_DATA for the messages that carry data of their own (Clone and IR writes) */
  flag?: number;
  /** the command of the answer, when it is not the request's (CLONE_DATA is answered CLONE_ACK) */
  want?: number;
}

export class Link {
  private rx = new Reassembler();
  private waiting: { want: number; done: (payload: Uint8Array) => void; fail: (e: Error) => void } | null = null;
  private queue: Promise<unknown> = Promise.resolve();
  private stop: () => void;

  readonly transport: Transport;
  readonly timeoutMs: number;

  constructor(transport: Transport, timeoutMs = 4000) {
    this.transport = transport;
    this.timeoutMs = timeoutMs;
    this.stop = transport.onPacket((p) => this.packet(p));
  }

  private packet(p: Uint8Array) {
    const r = this.rx.feed(p);
    const w = this.waiting;
    if (!r || !w) return;
    if (r.flag === FLAG_NAK && 'offset' in r) {
      w.fail(new PedalError(`the pedal rejected the packet at offset ${r.offset} (NAK)`));
    } else if ('cmd' in r && r.cmd === w.want) {
      w.done(r.payload);
    }
  }

  close() {
    this.stop();
    this.waiting?.fail(new PedalError('the link was closed'));
  }

  request(cmd: number, payload?: Uint8Array, opts: RequestOptions = {}): Promise<Uint8Array> {
    const run = () => this.once(cmd, payload, opts);
    const next = this.queue.then(run, run);
    this.queue = next.catch(() => undefined);
    return next;
  }

  private async once(cmd: number, payload: Uint8Array | undefined, opts: RequestOptions): Promise<Uint8Array> {
    const retries = opts.retries ?? 0;
    for (let attempt = 0; ; attempt++) {
      try {
        return await this.send(cmd, payload, opts.timeoutMs ?? this.timeoutMs, opts.flag ?? FLAG_REQ, opts.want ?? cmd);
      } catch (e) {
        if (!(e instanceof TimeoutError)) throw e;
        if (attempt >= retries) throw new NotWaveod(`no answer ${hex(cmd)} from the pedal`);
      }
    }
  }

  /** a message the pedal does not answer */
  async post(cmd: number, payload?: Uint8Array, flag = FLAG_DATA): Promise<void> {
    const run = async () => { for (const p of packets(message(cmd, payload), flag)) await this.transport.send(p); };
    const next = this.queue.then(run, run);
    this.queue = next.catch(() => undefined);
    return next;
  }

  private send(cmd: number, payload: Uint8Array | undefined, timeoutMs: number, flag: number, want: number): Promise<Uint8Array> {
    return new Promise<Uint8Array>((resolve, reject) => {
      this.rx = new Reassembler();
      const timer = setTimeout(() => { this.waiting = null; reject(new TimeoutError()); }, timeoutMs);
      const end = () => { clearTimeout(timer); this.waiting = null; };
      this.waiting = { want: want >>> 0, done: (p) => { end(); resolve(p); }, fail: (e) => { end(); reject(e); } };
      (async () => {
        for (const p of packets(message(cmd, payload), flag)) await this.transport.send(p);
      })().catch((e) => { end(); reject(e instanceof Error ? e : new PedalError(String(e))); });
    });
  }
}

class TimeoutError extends Error {}

export const hex = (n: number) => '0x' + (n >>> 0).toString(16).padStart(8, '0');
