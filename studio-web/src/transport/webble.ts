// Web Bluetooth: the editor's GATT channel (service 0809, characteristic af40), as the original's editor uses it.
// Packets are written without response and notified; the protocol above (src/proto/suite.ts) does the ACKs and repeats.
import { TransportError, type Transport } from './types.ts';

export const EDITOR_SERVICE = 0x0809;
export const EDITOR_CHAR = 0xaf40;
export const BLE_PACKET = 128;      // what the pedal notifies at most; a write is cut to the negotiated MTU by the stack

export async function openBle(namePrefix = 'GP-150'): Promise<Transport> {
  if (!navigator.bluetooth) throw new TransportError('this browser has no Web Bluetooth');
  const device = await navigator.bluetooth.requestDevice({
    filters: [{ namePrefix }],
    optionalServices: [EDITOR_SERVICE],
  });
  const gatt = await device.gatt!.connect();
  const service = await gatt.getPrimaryService(EDITOR_SERVICE);
  const char = await service.getCharacteristic(EDITOR_CHAR);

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
  await char.startNotifications();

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
