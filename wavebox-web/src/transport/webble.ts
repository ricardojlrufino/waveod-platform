// Web Bluetooth: the editor's GATT channel (service 0809, characteristic af40), as the original's editor uses it.
// Packets are written without response and notified; the protocol above (src/proto/suite.ts) does the ACKs and repeats.
import { TransportError, type Transport } from './types.ts';

export const EDITOR_SERVICE = 0x0809;
export const EDITOR_CHAR = 0xaf40;
export const BLE_PACKET = 128;      // what the pedal notifies at most; a write is cut to the negotiated MTU by the stack

/** the browser's list of the pedals nearby: only from a click, as the browser wants it */
export async function pickBle(namePrefix = 'GP-150'): Promise<BluetoothDevice> {
  if (!window.isSecureContext) throw new TransportError('Web Bluetooth needs localhost or https', 'insecure');
  if (!navigator.bluetooth) throw new TransportError('this browser has no Web Bluetooth', 'unsupported');
  return navigator.bluetooth.requestDevice({ filters: [{ namePrefix }], optionalServices: [EDITOR_SERVICE] }).catch((e) => {
    const canceled = e?.name === 'NotFoundError' && /cancel/i.test(e.message);
    throw new TransportError(String(e?.message ?? e), canceled ? 'canceled' : e?.name === 'NotFoundError' ? 'unreachable' : 'denied');
  });
}

export async function openBle(device: BluetoothDevice): Promise<Transport> {
  const char = await (async () => {
    const gatt = await device.gatt!.connect();
    const c = await (await gatt.getPrimaryService(EDITOR_SERVICE)).getCharacteristic(EDITOR_CHAR);
    return c.startNotifications();
  })().catch((e) => { device.gatt?.disconnect(); throw new TransportError(String(e?.message ?? e), 'unreachable'); });

  const listeners = new Set<(p: Uint8Array) => void>();
  const closers = new Set<(r: string) => void>();
  let closed = false;
  const onValue = () => {
    const v = char.value;
    if (v) {
      const p = new Uint8Array(v.buffer.slice(v.byteOffset, v.byteOffset + v.byteLength));
      listeners.forEach((l) => l(p));
    }
  };
  const onGone = () => { if (!closed) { closed = true; closers.forEach((c) => c('the Bluetooth link ended')); } };
  char.addEventListener('characteristicvaluechanged', onValue);
  device.addEventListener('gattserverdisconnected', onGone);

  return {
    kind: 'ble',
    label: device.name ?? 'BLE',
    async send(packet) {
      if (packet.length > BLE_PACKET) throw new TransportError('a BLE packet is at most 128 bytes');
      await char.writeValueWithoutResponse(packet as BufferSource);
    },
    onPacket(l) { listeners.add(l); return () => listeners.delete(l); },
    onClose(l) { closers.add(l); return () => closers.delete(l); },
    async close() {
      closed = true;
      char.removeEventListener('characteristicvaluechanged', onValue);
      device.removeEventListener('gattserverdisconnected', onGone);
      if (device.gatt?.connected) device.gatt.disconnect();
    },
  };
}
