// A WebSocket to the box (waveod-arm64) or to a bridge: each binary message is one packet, as the USB or BLE wire would carry it.
// The server is the one to say which framing it speaks (see `protocol` in the URL query or the hello below); this file only moves bytes.
import { TransportError, type Transport } from './types.ts';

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
    ws.onerror = () => reject(new TransportError(`cannot reach ${url}`));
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
