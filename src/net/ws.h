/*
 * waveod's editor protocol (editor/link.h: SysEx packets) over a WebSocket, for a page in a browser: one client at a time, each
 * binary message one packet, as the Web MIDI port or the USB one would carry it. Off unless asked for (--ws).
 */
#pragma once

#include <stdint.h>

/* listens on addr:port (addr 0 = 127.0.0.1); origin, if given, is the only Origin a page may connect from, or
   WS_LOCAL_PAGES: the pages served by this computer, and programs that send no Origin. 0 = ok */
#define WS_LOCAL_PAGES "local"
int ws_open(const char *addr, int port, const char *origin);
int ws_is_open(void);
/* from the main loop: accept, read, send what is queued */
void ws_poll(uint32_t now_ms);

/* the editor's channel (editor/link.c) on it: a page sends a SysEx packet in each binary message, and so is it sent */
int ws_ready(void);                             /* a page is connected */
int ws_read(uint8_t *buf, int max);             /* the bytes of the messages received since the last call */
int ws_write(const uint8_t *msg, int len);      /* one message; 0 = queued, -1 = no room */
int ws_tx_free(void);                           /* bytes of messages that fit now */

/* the pieces that do not need a socket */
void ws_accept_key(const char *key, char out[29]);              /* Sec-WebSocket-Accept of a client's Sec-WebSocket-Key */
/* a frame at the start of p: its length (header + payload) and where the payload is, unmasked in place;
   0 = not whole yet, -1 = not acceptable (too long, or a reserved bit) */
int ws_frame(uint8_t *p, int n, int *opcode, uint8_t **payload, int *len);
int ws_frame_head(int opcode, int len, uint8_t *out);           /* the header of a frame the server sends: its size */
