// What a person types as the address of the box or the desktop (Connect.svelte).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { wsAddress } from '../src/transport/websocket.ts';

test('an address typed becomes the WebSocket to open', () => {
  for (const [typed, url] of [
    ['127.0.0.1', 'ws://127.0.0.1:8765/'], ['127.0.0.1:9000', 'ws://127.0.0.1:9000/'], ['  box.local ', 'ws://box.local:8765/'],
    ['ws://10.0.0.2:8765/', 'ws://10.0.0.2:8765/'], ['WS://box', 'ws://box:8765/'], ['wss://box.example', 'wss://box.example/'],
    ['[::1]:9000', 'ws://[::1]:9000/'], ['[::1]', 'ws://[::1]:8765/'], ['box:80', 'ws://box/'], ['box/editor', 'ws://box:8765/editor'],
  ]) assert.equal(wsAddress(typed), url, typed);
});

test('what is no address is told, not tried', () => {
  for (const typed of ['', '   ', 'http://box', 'box:port', 'box:99999', 'my box', 'ws://', 'user@box', 'box#x'])
    assert.equal(wsAddress(typed), null, typed);
});
