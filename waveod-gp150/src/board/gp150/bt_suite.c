/*
 * The original's editor protocol (suite.h) over BLE: the frame of USB (midi_in.c) without F0 / F7 and with the data as
 * bytes, one to a packet of the characteristic af40:
 *   7F <crc7 of the rest> <total lo7 hi7> <offset lo7 hi7> <seq> <part> <data>
 *
 * What comes may take many packets (an effect to install) and some get lost on the way: the parts may arrive in any
 * order and more than once, and the sender repeats the message, with the same number, until its ACK. What one round
 * misses the next one fills in.
 */
#include "board/gp150/board.h"
#include "board/gp150/suite.h"
#include "fw/bytes.h"
#include "platform/time.h"

#define HEAD     8
#define PART_MAX 120                    /* of an object, in a packet, as the original */
#define ACKS     8
#define IN_MAX   (16 + (int)VFX_ROOM)   /* a message: its head, the slot and the largest container of one */
#define STALE_MS 5000                   /* a message left half way for so long is forgotten */

static struct suite suite __attribute__((section(".sdram_bss")));
static uint8_t in[IN_MAX] __attribute__((section(".sdram_bss")));
static uint8_t seen[IN_MAX / 8 + 1];     /* a bit for each byte that came */
static int in_total, in_have, in_seq;   /* the message being put together; in_total 0 = none */
static uint32_t in_at;
static uint8_t ack[ACKS];
static int acks;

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

static void say(struct bt_link *link, int total, int off, int seq, int part, const uint8_t *data, int n)
{
    uint8_t p[HEAD + PART_MAX] = { 0x7f, 0, (uint8_t)(total & 0x7f), (uint8_t)(total >> 7), (uint8_t)(off & 0x7f),
                                   (uint8_t)(off >> 7), (uint8_t)seq, (uint8_t)part };
    for (int i = 0; i < n; i++)
        p[HEAD + i] = data[i];
    p[1] = crc8(p + 2, HEAD - 2 + n) & 0x7f;
    bt_link_say(link, p, HEAD + n);
}

/* a packet with data; 1 = the message is whole, in `in` */
static int put(const uint8_t *p, int n, uint32_t now)
{
    int total = p[2] | p[3] << 7, off = p[4] | p[5] << 7;
    n -= HEAD;
    if (total > IN_MAX || off + n > total)
        return 0;
    if (total != in_total || p[6] != in_seq || now - in_at > STALE_MS) {
        in_total = total;
        in_seq = p[6];
        in_have = 0;
        for (unsigned i = 0; i < sizeof seen; i++)
            seen[i] = 0;
    }
    in_at = now;
    for (int i = off; i < off + n; i++) {
        uint8_t bit = (uint8_t)(1u << (i & 7));
        in_have += !(seen[i >> 3] & bit);
        seen[i >> 3] |= bit;
        in[i] = p[HEAD + i - off];
    }
    if (in_have < total)
        return 0;
    in_total = 0;                       /* the next packet starts another, or this one again */
    return total >= 12 && in[0] == 1 && rd16(in + 2) == total - 4 && crc8(in + 4, total - 4) == in[1];
}

void bt_suite_poll(struct bt_link *link)
{
    const uint8_t *p;
    int n;
    if (!bt_link_ble_up(link)) {
        suite_close(&suite);
        acks = in_total = 0;
    }
    while ((n = bt_link_packet(link, &p)) > 0) {
        if (n <= HEAD || p[0] != 0x7f || (crc8(p + 2, n - 2) & 0x7f) != p[1])      /* without data: the other side's ACK */
            continue;
        int total = p[2] | p[3] << 7;
        if (!put(p, n, time_ms()))
            continue;
        if (acks < ACKS)
            ack[acks++] = p[6];
        suite_take(&suite, in + 4, total - 4);
    }
    if (!bt_link_can_say(link))
        return;
    if (acks) {
        say(link, 0, 0, ack[0], 0, 0, 0);
        acks--;
        for (int i = 0; i < acks; i++)
            ack[i] = ack[i + 1];
        return;
    }
    int total, off;
    if ((n = suite_next(&suite, PART_MAX, &p, &total, &off)) > 0)
        say(link, total, off, suite.seq, suite.part, p, n);
}
