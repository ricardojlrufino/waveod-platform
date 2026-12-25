// A WebSocket to the box (wavebox) or to a bridge: each binary message is one packet, as the USB or BLE wire would carry it.
// The server is the one to say which framing it speaks (see `protocol` in the URL query or the hello below); this file only moves bytes.
import { TransportError, type Transport } from './types.ts';

export const WS_PORT = 8765;               // waveod-desktop's, taken when the address has none

/** what a person types (HOST, HOST:PORT, ws://...) as the address of a WebSocket; null when it is none */
export function wsAddress(typed: string): string | null {
  const s = typed.trim();
  if (!s || /\s/.test(s)) return null;
  const scheme = /^([a-z][a-z0-9+.-]*):\/\//i.exec(s);
  if (scheme && !/^wss?$/i.test(scheme[1])) return null;
  let u: URL;
  try { u = new URL(scheme ? s : `ws://${s}`); } catch { return null; }
  if (!u.hostname || u.username || u.hash) return null;
  const said = /^[^/]*:\d+$/.test((scheme ? s.slice(scheme[0].length) : s).split('/')[0]);     // URL drops a port 80 that was typed
  if (!said && u.protocol === 'ws:') u.port = String(WS_PORT);
  return u.href;
}

export function openWebSocket(url: string, protocols?: string | string[]): Promise<Transport> {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(url, protocols);
    ws.binaryType = 'arraybuffer';
    const listeners = new Set<(p: Uint8Array) => void>();
    const closers = new Set<(r: string) => void>();
    let closed = false;
    ws.onmessage = (e) => {
      if (e.data instanceof ArrayBuffer) {
        const p = new Uint8Array(e.data);
        listeners.forEach((l) => l(p));
      }                                                 // text frames are not part of the wire
    };
    ws.onerror = () => reject(new TransportError(`cannot reach ${url}`, 'unreachable'));
    ws.onclose = (e) => { if (!closed) { closed = true; closers.forEach((c) => c(e.reason || 'the server closed the link')); } };
    ws.onopen = () => {
      ws.onerror = null;
      resolve({
        kind: 'websocket',
        label: url,
        async send(packet) {
          if (ws.readyState !== WebSocket.OPEN) throw new TransportError('the link is closed');
          ws.send(packet as BufferSource);
        },
        onPacket(l) { listeners.add(l); return () => listeners.delete(l); },
        onClose(l) { closers.add(l); return () => closers.delete(l); },
        async close() { closed = true; ws.close(); },
      });
    };
  });
}
