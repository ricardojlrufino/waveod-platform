/*
 * The USB MIDI port the editor's link (editor/link.c) uses, on the WebSocket (ws.c): the same five calls as usb/usb_midi.c, for
 * the builds that have no USB device. A page is the one that is "connected".
 */
#include "usb/usb_midi.h"
#include "platform/linux/ws.h"

int usb_midi_ready(void) { return ws_ready(); }
int usb_midi_read(uint8_t *buf, int max) { return ws_read(buf, max); }
int usb_midi_write(const uint8_t *msg, int len) { return ws_write(msg, len); }
int usb_midi_tx_free(void) { return ws_tx_free(); }
uint32_t usb_midi_tx_stalled_ms(void) { return 0; }       /* the socket takes what it can; a page that is gone is dropped */
