/*
 * What the computer asks of the pedal over MIDI, in the original's framing (tools/gp150/core/flash.py):
 * - restart into the update mode, with the messages the original firmware takes, so that
 *   `python -m core flash IMAGE --enter` works on a pedal running waveod;
 * - waveod's own group 0x5756: write a preset into the store. The computer converts the original's presets to
 *   waveod's format (tools/gp150/presets.py).
 * - the original's editor protocol (suite.h): presets, effects and their values; effects to install (vfx.h).
 *
 *   frame:   F0 7F <chk> <tot lo7> <tot hi7> <off lo7> <off hi7> <seq> <frag> <payload as nibbles> F7
 *   message: 01 <crc> <len u16> <grp u16> <cmd u16> <cmd u16> <0002 u16> <arguments>
 *
 * Taken: the SYNC frame, "open" (0103/1070), "enter update" (0000/0070) for a GP-150 image and "store preset" (5756/0001:
 * u16 preset from 0, the preset in waveod's format, fw/wv_preset.h). Everything else is ignored, and a message is acted on only when whole and with a
 * good CRC.
 */
#include "ui/gp150/gp_slots.h"
#include <string.h>
#include "board/gp150/board.h"
#include "board/gp150/suite.h"
#include "engine/gp150/box_msgs.h"
#include "platform/midi_hw.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_presets.h"
#include "usb/usb_midi.h"

#define FRAME_MAX   260                     /* 119 payload bytes as nibbles and 10 around them */
#define PART_MAX    119                     /* of an object, in a frame */
#define SILENT_MS   1000                    /* what we send is not read: no application there */
#define MESSAGE_MAX (28 + GP_SLOT_DATA + 4)  /* a response for a slot, with its name; an effect or a preset is smaller */
_Static_assert(MESSAGE_MAX >= 16 + VFX_ROOM, "an effect for a slot fits");

static uint8_t frame[FRAME_MAX], message[MESSAGE_MAX] __attribute__((section(".sdram_bss")));
static int frame_len, got, seq_in, seq_out;
static struct suite suite __attribute__((section(".sdram_bss")));

static uint8_t crc8(const uint8_t *p, int n)
{
    uint8_t c = 0;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++)
            c = (uint8_t)(c & 0x80 ? c << 1 ^ 0x31 : c << 1);
    }
    return c;
}

/* one frame to the computer: total / offset of the message, its counter, the payload */
static void send_part(int total, int off, int seq, int part, const uint8_t *data, int len)
{
    uint8_t f[256];
    int n = 0;
    f[n++] = 0xf0;
    f[n++] = 0x7f;
    f[n++] = 0;                             /* the CRC, below */
    f[n++] = (uint8_t)(total & 0x7f);
    f[n++] = (uint8_t)(total >> 7);
    f[n++] = (uint8_t)(off & 0x7f);
    f[n++] = (uint8_t)(off >> 7);
    f[n++] = (uint8_t)(seq & 0x7f);
    f[n++] = (uint8_t)part;                 /* from 1; 0 = no data */
    for (int i = 0; i < len && n + 3 <= (int)sizeof f; i++) {
        f[n++] = data[i] >> 4;
        f[n++] = data[i] & 0x0f;
    }
    f[2] = crc8(f + 3, n - 3) & 0x7f;
    f[n++] = 0xf7;
    usb_midi_write(f, n);
}

static void send(int total, int off, int seq, const uint8_t *data, int len)
{
    send_part(total, off, seq, len ? 1 : 0, data, len);
}

/* Debugging from the computer (tools/gp150/peek.py): read or write the pedal's memory and
   peripherals while it plays. Temporary: out before a release. */
#define PEEK_MAX 64

static void peek(uint32_t addr, int n)
{
    uint8_t answer[4 + 8 + PEEK_MAX] = { 1, 0, 0, 0, 0x56, 0x57, 0x10, 0x00 };
    if (n > PEEK_MAX)
        n = PEEK_MAX;
    for (int i = 0; i < 4; i++)
        answer[8 + i] = (uint8_t)(addr >> (8 * i));
    if (!(addr & 3) && !(n & 3))                /* registers are read whole */
        for (int i = 0; i < n; i += 4) {
            uint32_t v = *(volatile uint32_t *)(uintptr_t)(addr + (uint32_t)i);
            memcpy(answer + 12 + i, &v, 4);
        }
    else
        for (int i = 0; i < n; i++)
            answer[12 + i] = *(volatile uint8_t *)(uintptr_t)(addr + (uint32_t)i);
    answer[2] = (uint8_t)(8 + n);
    answer[1] = crc8(answer + 4, 8 + n);
    send(12 + n, 0, seq_out, answer, 12 + n);
    seq_out = (seq_out + 1) & 0x7f;
}

static uint32_t word(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* a whole message: enum midi_asked */
static int handle(void)
{
    int len = got - 4;
    if (got < 12 || message[0] != 1 || (message[2] | message[3] << 8) > len)
        return 0;
    len = message[2] | message[3] << 8;
    const uint8_t *body = message + 4;
    if (len < 4 || crc8(body, len) != message[1])
        return 0;
    int grp = body[0] | body[1] << 8, cmd = body[2] | body[3] << 8;
    send(0, 0, seq_in, 0, 0);               /* ACK */
    if (grp == 0 && cmd == 0x0070) {
        /* the arguments describe the file to be written; its model name is 16 bytes in */
        return len >= 8 + 16 + 16 && memcmp(body + 8 + 16, "GP-150", 6) == 0 ? MIDI_UPDATE : 0;
    } else if (grp == 0x5756 && cmd == 0x0001 && len >= 10) {
        /* answer: 01 crc len, grp cmd, u16 status (enum gp_stored), u16 0 */
        int status = gp_app_store(body[8] | body[9] << 8, body + 10, len - 10);
        uint8_t answer[12] = { 1, 0, 8, 0, 0x56, 0x57, 0x01, 0x00, (uint8_t)status };
        answer[1] = crc8(answer + 4, 8);
        send(sizeof answer, 0, seq_out, answer, sizeof answer);
        seq_out = (seq_out + 1) & 0x7f;
        return status == GP_STORED ? MIDI_PRESETS : 0;
    } else if (grp == 0x5756 && cmd == 0x0020 && len >= 8 + 4) {
        /* a slot of the user's (tools/gp150/slots.py): u8 slot, u8 op (0 erase, 1 write, 2 read its header),
           u16 length, name[16], data. The answer: u16 status (0 = done), u16 0, the header for op 2 */
        int slot = body[8], op = body[9], n = body[10] | body[11] << 8, status = -1;
        uint8_t answer[4 + 8 + sizeof(struct gp_slot)] = { 1, 0, 8, 0, 0x56, 0x57, 0x20, 0x00 };
        const struct gp_slot *h = 0;
        if (op == 0)
            status = gp_slot_erase(slot);
        else if (op == 1 && len >= 8 + 4 + 16 + n)
            status = gp_slot_write(slot, (const char *)body + 12, body + 28, (uint32_t)n);
        else if (op == 2 && (h = gp_slot(slot)) != 0)
            status = 0;
        answer[8] = status ? 1 : 0;
        if (h) {
            memcpy(answer + 12, h, sizeof *h);
            answer[2] = (uint8_t)(8 + sizeof *h);
        }
        int size = 4 + answer[2];
        answer[1] = crc8(answer + 4, answer[2]);
        send(size, 0, seq_out, answer, size);
        seq_out = (seq_out + 1) & 0x7f;
        return op < 2 ? MIDI_SLOTS : 0;
    } else if (grp == 0x5756 && cmd == 0x0010 && len >= 8 + 6) {
        peek(word(body + 8), body[12] | body[13] << 8);
    } else if (grp == 0x5756 && cmd == 0x0011 && len >= 8 + 8) {
        *(volatile uint32_t *)(uintptr_t)(word(body + 8) & ~3u) = word(body + 12);
        peek(word(body + 8) & ~3u, 4);
    } else {
        suite_take(&suite, body, len);
    }
    return 0;
}

static int frame_done(void)
{
    if (frame_len < 10 || frame[1] != 0x7f || (crc8(frame + 3, frame_len - 4) & 0x7f) != frame[2])
        return 0;
    int total = frame[3] | frame[4] << 7, off = frame[5] | frame[6] << 7, seq = frame[7];
    int n = (frame_len - 10) / 2;
    if (!total) {
        if (off == 0x0181 && !seq)          /* SYNC */
            send(0, 0x0182, 0, 0, 0);
        return 0;                           /* else an ACK of ours */
    }
    if (!off) {
        got = 0;
        seq_in = seq;
    }
    if (seq != seq_in || off != got || total > (int)MESSAGE_MAX || got + n > total) {
        got = 0;
        return 0;
    }
    for (int i = 0; i < n; i++)
        message[got++] = (uint8_t)(frame[9 + 2 * i] << 4 | (frame[10 + 2 * i] & 0x0f));
    if (got < total)
        return 0;
    int r = handle();
    got = 0;
    return r;
}

/* control and program changes, on any channel (running status too); other messages are passed over. One state per
   port. */
struct channel { uint8_t status, data, have; };

static void channel_byte(struct channel *c, uint8_t b)
{
    if (b >= 0x80) {
        c->status = b < 0xf0 ? b : 0;
        c->have = 0;
    } else if ((c->status & 0xf0) == 0xc0) {
        gp_app_program(b);
    } else if ((c->status & 0xf0) == 0xb0) {
        if (c->have)
            gp_app_cc(c->data, b);
        c->data = b;
        c->have = !c->have;
    }
}

void midi_trs_poll(void)
{
    static struct channel trs;
    uint8_t in[64];
    int n;
    while ((n = midi_uart_read(in, sizeof in)) > 0)
        for (int i = 0; i < n; i++)
            if (in[i] < 0xf8)
                channel_byte(&trs, in[i]);
}

int midi_poll(void)
{
    uint8_t in[64];
    int n, asked = 0;
    static struct channel usb;
    if (!usb_midi_ready() || usb_midi_tx_stalled_ms() > SILENT_MS)
        suite_close(&suite);
    while ((n = usb_midi_read(in, sizeof in)) > 0) {
        box_msgs_feed(in, n);               /* waveOD's editor takes its own SysEx out of the same bytes */
        for (int i = 0; i < n; i++) {
            uint8_t b = in[i];
            if (b >= 0xf8)                  /* real time bytes may come in the middle of anything */
                continue;
            if (b == 0xf0) {
                channel_byte(&usb, b);
                frame_len = 0;
            } else if (!frame_len) {
                channel_byte(&usb, b);
                continue;
            }
            if (frame_len == FRAME_MAX) {
                frame_len = 0;
                continue;
            }
            frame[frame_len++] = b;
            if (b == 0xf7) {
                asked |= frame_done();
                frame_len = 0;
            }
        }
    }
    box_msgs_poll();
    const uint8_t *part;
    int total, off;
    while (usb_midi_tx_free() >= 2 * PART_MAX + 10 && (n = suite_next(&suite, PART_MAX, &part, &total, &off)) > 0)
        send_part(total, off, suite.seq, suite.part, part, n);
    return asked;
}
