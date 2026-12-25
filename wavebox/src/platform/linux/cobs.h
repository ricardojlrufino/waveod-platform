/*
 * The panel's serial link: each packet of the editor's BLE channel (board/gp150/bt_suite.c) COBS-encoded between two
 * zero bytes. Text (the logs of either side) has no zeros, so it can share the line: what is between frames is text.
 * A packet of one byte is the "still here" of each side, every LINK_PING_MS; neither protocol takes it.
 * Used by this side (link.c) and by the panel (uart.cpp).
 */
#pragma once

#include <stdint.h>

#define LINK_PACKET     200
#define LINK_FRAME      (LINK_PACKET + LINK_PACKET / 254 + 3)
#define LINK_PING       0x7e
#define LINK_PING_MS    500
#define LINK_LOST_MS    2000

/* the frame of packet p, zeros around it: its length */
static inline int link_encode(const uint8_t *p, int n, uint8_t *out)
{
    int code_at = 1, at = 2;
    uint8_t code = 1;
    out[0] = 0;
    for (int i = 0; i < n; i++) {
        if (p[i]) {
            out[at++] = p[i];
            code++;
        }
        if (!p[i] || code == 0xff) {
            out[code_at] = code;
            code_at = at++;
            code = 1;
        }
    }
    out[code_at] = code;
    out[at++] = 0;
    return at;
}

/* the bytes between two zeros, in place: the packet's length, -1 = not a frame */
static inline int link_decode(uint8_t *f, int n)
{
    int in = 0, out = 0;
    while (in < n) {
        int code = f[in++];
        if (!code || in + code - 1 > n)
            return -1;
        for (int i = 1; i < code; i++)
            f[out++] = f[in++];
        if (code != 0xff && in < n)
            f[out++] = 0;
    }
    return out;
}
