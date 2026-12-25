// A transport moves the packets of a protocol, nothing more. What a packet is depends on the wire:
//   Web MIDI    one SysEx message, F0 ... F7
//   Web BLE     one write to / notification of the editor's characteristic (service 0809, af40), at most 128 bytes
//   WebSocket   one binary message (the box's server, or a bridge): the same bytes the USB or BLE wire would carry
// The protocol drivers (src/proto) frame, compress and reassemble on top; they do not know which wire is under them.

export type TransportKind = 'midi' | 'ble' | 'websocket';

export interface Transport {
  readonly kind: TransportKind;
  /** the device or address, for the status line */
  readonly label: string;
  /** one packet to the pedal; resolves when the wire took it */
  send(packet: Uint8Array): Promise<void>;
  /** the packets from the pedal, in order; returns what stops the listening */
  onPacket(listener: (packet: Uint8Array) => void): () => void;
  /** the link ended (unplugged, out of range, the server closed it); not called after close() */
  onClose(listener: (reason: string) => void): () => void;
  close(): Promise<void>;
}

/** why there is no link: 'none' = no such device now; 'canceled' = the person closed the browser's list */
export type LinkFault = 'none' | 'canceled' | 'insecure' | 'unsupported' | 'denied' | 'busy' | 'silent' | 'unreachable' | 'failed';

export class TransportError extends Error {
  readonly code: LinkFault;
  constructor(message: string, code: LinkFault = 'failed') { super(message); this.code = code; }
}
