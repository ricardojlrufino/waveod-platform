/*
 * The GP-150's Bluetooth link (board/gp150/bt_link.c). The frames expected here were taken from the V1.1.1 app
 * running in emulation with the module simulated, and the module's from the pedal's own SPI, 2026-12-12
 * (docs/gp150/bluetooth.md).
 */
#include <string.h>
#include "board/gp150/bt_link.h"
#include "test.h"

static const uint8_t classic_on[] = { 0x7f, 0x6a, 0x0a, 0, 0, 0, 0x01, 0x01, 0x01, 0xeb, 0x06, 0,
                                      0x01, 0x01, 0x01, 0, 0x01, 0 };
/* the module's: its notices are type 0, unlike the commands; the reply to a command has bit 3 and no argument */
static const uint8_t status_on[] = { 0x7f, 0x60, 0x0a, 0, 0, 0, 0x3c, 0x01, 0x01, 0xbb, 0x06, 0,
                                     0x00, 0x01, 0x03, 0, 0x01, 0 };
static const uint8_t ble_status[] = { 0x7f, 0x27, 0x0a, 0, 0, 0, 0x3e, 0x01, 0x01, 0x2e, 0x06, 0,
                                      0x00, 0x01, 0x06, 0, 0x01, 0 };
static const uint8_t reply[] = { 0x7f, 0x68, 0x08, 0, 0, 0, 0x3b, 0x01, 0x01, 0xae, 0x04, 0, 0x08, 0x01, 0x01, 0 };
static const uint8_t ack1[] = { 0x7f, 0x74, 0, 0, 0, 0, 0x01, 0 };

/* the editor's channel over it (bt_suite.c), with what it hands over kept here */
static struct { int times, len; uint8_t body[9000]; } taken;
static int keep_body(const uint8_t *body, int len);
#include "board/gp150/board.h"
#include "board/gp150/suite.h"
#include "platform/time.h"
#define suite_take(s, body, len)                keep_body(body, len)
#define suite_close(s)                          ((void)0)
#define suite_next(s, max, p, total, off)       (*(p) = 0, *(total) = *(off) = 0)
#define time_ms()                               bt_test_now
static uint32_t bt_test_now;
#include "board/gp150/bt_suite.c"
#undef suite_take
#undef suite_close
#undef suite_next
#undef time_ms
static int keep_body(const uint8_t *body, int len)
{
    taken.times++;
    taken.len = len;
    memcpy(taken.body, body, (size_t)len);
    return 1;
}

/* the part of a message at `off`, as if it had come over the link */
static void arrive(struct bt_link *b, const uint8_t *m, int total, int off, int number)
{
    uint8_t p[HEAD + PART_MAX] = { 0x7f, 0, (uint8_t)(total & 127), (uint8_t)(total >> 7), (uint8_t)(off & 127),
                                   (uint8_t)(off >> 7), (uint8_t)number };
    int n = total - off < PART_MAX ? total - off : PART_MAX;
    memcpy(p + HEAD, m + off, (size_t)n);
    p[1] = crc8(p + 2, HEAD - 2 + n) & 0x7f;
    memcpy(&b->in[b->in_end][1], p, (size_t)(HEAD + n));
    b->in[b->in_end][0] = (uint8_t)(HEAD + n);
    b->in_end = (uint8_t)((b->in_end + 1) % BT_PACKETS);
    bt_suite_poll(b);
}

static int confirmed(struct bt_link *b, int number)
{
    bt_suite_poll(b);
    int yes = b->out_len == HEAD && b->out[6] == number && !b->out[2] && !b->out[3];
    b->out_len = 0;
    return yes;
}

static void long_messages(void)
{
    static uint8_t m[IN_MAX + PART_MAX];
    struct bt_link b;
    bt_link_init(&b);
    b.want = b.client = 1;
    for (int i = 4; i < IN_MAX; i++)
        m[i] = (uint8_t)(i * 37 >> 3);
    m[0] = 1;
    m[2] = (uint8_t)((IN_MAX - 4) & 255);
    m[3] = (uint8_t)((IN_MAX - 4) >> 8);
    m[1] = crc8(m + 4, IN_MAX - 4);
    int last = (IN_MAX - 1) / PART_MAX * PART_MAX;
    for (int off = last; off >= 0; off -= PART_MAX)     /* backwards, every seventh lost */
        if (off / PART_MAX % 7)
            arrive(&b, m, IN_MAX, off, 5);
    CHECK(!taken.times && !confirmed(&b, 5), "not whole: not taken");
    for (int off = 0; off <= last && !taken.times; off += PART_MAX)
        arrive(&b, m, IN_MAX, off, 5);
    CHECK(taken.times == 1 && taken.len == IN_MAX - 4 && !memcmp(taken.body, m + 4, IN_MAX - 4) && confirmed(&b, 5),
          "whole after the second round (%d, %d)", taken.times, taken.len);

    /* a half of one, then another with another number; and the same number long after */
    taken.times = 0;
    arrive(&b, m, IN_MAX, 0, 6);
    m[PART_MAX + 7] ^= 1;
    for (int off = PART_MAX; off <= last; off += PART_MAX)
        arrive(&b, m, IN_MAX, off, 7);
    CHECK(!taken.times, "parts of two messages do not make one");
    bt_test_now += STALE_MS + 1;
    arrive(&b, m, IN_MAX, 0, 7);
    CHECK(!taken.times, "nor do old ones");
    for (int off = PART_MAX; off <= last; off += PART_MAX)
        arrive(&b, m, IN_MAX, off, 7);
    CHECK(!taken.times && !confirmed(&b, 7), "a damaged one is not confirmed");
    arrive(&b, m, IN_MAX + 1, 0, 8);
    arrive(&b, m, IN_MAX + 1, last, 8);
    CHECK(!taken.times && !in_total, "nor one too long");
}

static int is_command(const uint8_t *f, int n, int cmd, int on)
{
    return n == 18 && f[12] == 1 && f[13] == 1 && f[14] == cmd && f[16] == on;
}

void test_bt(void)
{
    struct bt_link b;
    uint8_t f[BT_FRAME_MAX];
    int n;

    long_messages();
    bt_link_init(&b);
    n = bt_link_tx(&b, f, 1000);
    CHECK(n == 16 && f[12] == 1 && f[14] == 0x0e, "boot query, got %d", n);
    CHECK(bt_link_state(&b) == BT_OFF, "off at the start");

    bt_link_init(&b);
    b.hello = 0;
    CHECK(bt_link_tx(&b, f, 1000) == 0, "nothing to say while off");
    bt_link_want(&b, 1);
    n = bt_link_tx(&b, f, 1000);
    CHECK(n == (int)sizeof classic_on && !memcmp(f, classic_on, sizeof classic_on), "the original's frame, got %d", n);
    CHECK(bt_link_state(&b) == BT_ASKED, "asked");
    CHECK(bt_link_tx(&b, f, 1100) == 0, "waits for the ACK");
    n = bt_link_tx(&b, f, 1000 + BT_ACK_MS);
    CHECK(is_command(f, n, 7, 1), "given up after %d ms: the BLE switch next", BT_ACK_MS);

    /* the module's ACK frees the link at once */
    uint8_t ack[sizeof ack1];
    memcpy(ack, ack1, sizeof ack);
    bt_link_rx(&b, ack, sizeof ack);
    CHECK(b.waiting == 2, "an ACK of another id changes nothing");
    CHECK(bt_link_tx(&b, f, 1350) == 0, "still waiting");

    /* unconfirmed switches are asked again */
    n = bt_link_tx(&b, f, 1700);
    CHECK(is_command(f, n, 1, 1), "classic again");

    /* the reply to a command: acknowledged, says nothing about the state */
    bt_link_rx(&b, reply, sizeof reply);
    n = bt_link_tx(&b, f, 1701);
    CHECK(n == (int)sizeof ack1 && f[6] == 0x3b && !f[2] && !f[4], "ACK of the reply, got %d", n);
    CHECK(!b.classic && bt_link_state(&b) == BT_ASKED, "a reply is not a status");

    /* a status: acknowledged, and the state follows */
    bt_link_rx(&b, status_on, sizeof status_on);
    n = bt_link_tx(&b, f, 1701);
    CHECK(n == (int)sizeof ack1 && f[6] == 0x3c, "ACK of the notice, got %d", n);
    CHECK(b.classic == 1 && bt_link_state(&b) == BT_ON, "on");
    bt_link_rx(&b, ble_status, sizeof ble_status);
    CHECK(bt_link_tx(&b, f, 1702) == 8 && f[6] == 0x3e, "second ACK");
    CHECK(b.ble == 1, "BLE on");
    b.waiting = 0;
    CHECK(bt_link_tx(&b, f, 9000) == 0, "confirmed: quiet");

    /* off: both switches at once, then until the module says so */
    bt_link_want(&b, 0);
    n = bt_link_tx(&b, f, 9100);
    CHECK(is_command(f, n, 1, 0), "classic off");
    b.waiting = 0;
    n = bt_link_tx(&b, f, 9110);
    CHECK(is_command(f, n, 7, 0), "BLE off");
    CHECK(bt_link_state(&b) == BT_OFF, "shown off");

    /* the states are levels, as the pedal's module sent them with a phone: 1, 3, then 7; BLE 2 waits, 4 is linked */
    bt_link_init(&b);
    b.hello = 0;
    bt_link_want(&b, 1);
    static const struct { uint8_t cmd, value; enum bt_state state; } said[] = {
        { 3, 1, BT_ON }, { 6, 2, BT_ON }, { 3, 3, BT_LINKED }, { 3, 7, BT_LINKED }, { 3, 1, BT_ON },
        { 6, 4, BT_LINKED },
    };
    for (unsigned i = 0; i < sizeof said / sizeof said[0]; i++) {
        uint8_t s[] = { 0x7f, 0, 0x0a, 0, 0, 0, (uint8_t)(i + 1), 0x01, 0x00, 0, 0x06, 0,
                        0x00, 0x01, said[i].cmd, 0, said[i].value, 0 };
        uint8_t c = 0;                  /* the header's CRC; the body's is not asked for (flags 0) */
        for (unsigned k = 2; k < sizeof s; k++) {
            c ^= s[k];
            for (int bit = 0; bit < 8; bit++)
                c = (uint8_t)(c & 0x80u ? (uint8_t)(c << 1) ^ 0x31u : (uint8_t)(c << 1));
        }
        s[1] = c & 0x7f;
        bt_link_rx(&b, s, sizeof s);
        CHECK(bt_link_state(&b) == said[i].state, "state %u of module value %u", said[i].cmd, said[i].value);
    }

    /* MIDI over BLE (service 4, command 2: u32 length, bytes), with and without the BLE-MIDI envelope */
    static const struct { uint8_t len, bytes[12]; int cc, value; } midi[] = {
        { 3, { 0xb0, 43, 127 }, 43, 127 },
        { 5, { 0x80, 0x80, 0xb0, 54, 0 }, 54, 0 },
        { 5, { 0xbf, 0xf0, 0xb5, 44, 64 }, 44, 64 },            /* a timestamp that looks like a SysEx */
        { 5, { 0x80, 0xb0, 0x90, 60, 100 }, -1, 0 },            /* a note */
        { 6, { 0xf0, 0x7f, 1, 2, 3, 0xf7 }, -1, 0 },
    };
    bt_link_init(&b);
    for (unsigned i = 0; i < sizeof midi / sizeof midi[0]; i++) {
        int len = midi[i].len, cc = -1, value = 0;
        uint8_t s[40] = { 0x7f, 0, (uint8_t)(12 + len), 0, 0, 0, (uint8_t)(i + 1), 1, 0, 0, (uint8_t)(8 + len), 0,
                          0x00, 0x04, 0x02, 0, (uint8_t)len };
        memcpy(s + 20, midi[i].bytes, (size_t)len);
        uint8_t c = 0;
        for (int k = 2; k < 20 + len; k++) {
            c ^= s[k];
            for (int bit = 0; bit < 8; bit++)
                c = (uint8_t)(c & 0x80u ? (uint8_t)(c << 1) ^ 0x31u : (uint8_t)(c << 1));
        }
        s[1] = c & 0x7f;
        bt_link_rx(&b, s, 20 + len);
        int got = bt_link_cc(&b, &cc, &value);
        CHECK(got == (midi[i].cc >= 0) && cc == midi[i].cc && value == midi[i].value, "BLE MIDI %u: CC %d = %d", i, cc,
              value);
        CHECK(!bt_link_cc(&b, &cc, &value), "BLE MIDI %u: one at most", i);
    }

    /* as the pedal's module sent it, 2026-12-15 */
    static const uint8_t cc44[] = { 0x7f, 0x0d, 0x0f, 0, 0, 0, 0x1c, 0x01, 0x01, 0xfe, 0x0b, 0,
                                    0x00, 0x04, 0x02, 0, 0x03, 0, 0, 0, 0xb0, 0x2c, 0x7f };
    int number = 0, level = 0;
    bt_link_init(&b);
    bt_link_rx(&b, cc44, sizeof cc44);
    CHECK(bt_link_cc(&b, &number, &level) && number == 44 && level == 127, "the pedal's frame: CC %d = %d", number,
          level);

    /* the editor's channel (service 4, command 1): as the pedal's module sent it, 2026-12-15 */
    static const uint8_t asked[] = { 0x7f, 0x4f, 0x23, 0, 0, 0, 0x28, 0x01, 0x01, 0x05, 0x1f, 0,
                                     0x00, 0x04, 0x01, 0, 0x17, 0, 0, 0, 0x7f, 0x29, 0x0f, 0, 0, 0, 0x21, 0,
                                     0x01, 0x82, 0x0b, 0, 0x03, 0x03, 0x11, 0x30, 0x11, 0x30, 0x02, 0, 0xff, 0xff, 0x01 };
    /* and an answer as the original app sends it (run in emulation) */
    static const uint8_t told[] = { 0x7f, 0x2f, 0x14, 0, 0, 0, 0x13, 0x01, 0x01, 0x63, 0x10, 0,
                                    0x00, 0x04, 0x01, 0, 0x08, 0, 0, 0, 0x7f, 0x05, 0, 0, 0, 0, 0x22, 0 };
    const uint8_t *packet;
    bt_link_init(&b);
    b.hello = 0;
    bt_link_rx(&b, asked, sizeof asked);
    n = bt_link_packet(&b, &packet);
    CHECK(n == 23 && !memcmp(packet, asked + 20, 23) && !bt_link_packet(&b, &packet), "the editor's packet, got %d", n);
    b.acks = 0;
    b.id = 0x12;
    bt_link_say(&b, told + 20, 8);
    CHECK(!bt_link_can_say(&b), "one at a time");
    n = bt_link_tx(&b, f, 100);
    CHECK(n == (int)sizeof told && !memcmp(f, told, sizeof told), "the original's answer, got %d", n);
    memset(f, 0, sizeof f);
    CHECK(!bt_link_tx(&b, f, 100 + BT_RESEND_MS - 1), "waits for the module");
    n = bt_link_tx(&b, f, 100 + BT_RESEND_MS);
    CHECK(n == (int)sizeof told && !memcmp(f, told, sizeof told), "missed by the module: the same frame again, got %d", n);
    uint8_t ok13[8] = { 0x7f, 0, 0, 0, 0, 0, 0x13, 0 };
    uint8_t sum = 0;
    for (int k = 2; k < 8; k++) {
        sum ^= ok13[k];
        for (int bit = 0; bit < 8; bit++)
            sum = (uint8_t)(sum & 0x80u ? (uint8_t)(sum << 1) ^ 0x31u : (uint8_t)(sum << 1));
    }
    ok13[1] = sum & 0x7f;
    bt_link_rx(&b, ok13, sizeof ok13);
    CHECK(!bt_link_tx(&b, f, 5000), "confirmed: not again");
    uint8_t most[BT_PACKET] = { 0 };
    bt_link_init(&b);
    b.hello = 0;
    bt_link_say(&b, most, sizeof most);
    n = bt_link_tx(&b, f, 100);
    CHECK(n == BT_FRAME_MAX && (f[2] | f[3] << 7) == n - 8, "the longest packet fills a frame, got %d", n);

    /* broken frames are ignored */
    bt_link_init(&b);
    b.hello = 0;
    uint8_t bad[sizeof status_on];
    memcpy(bad, status_on, sizeof bad);
    bad[16] ^= 1;
    bt_link_rx(&b, bad, sizeof bad);
    CHECK(!b.acks && !b.classic, "bad header CRC");
    bt_link_rx(&b, status_on, 7);
    bt_link_rx(&b, status_on, sizeof status_on - 1);
    CHECK(!b.acks && !b.classic, "cut short");
    uint8_t junk[BT_FRAME_MAX];
    for (int round = 0, x = 1; round < 20000; round++) {
        int len = round % (BT_FRAME_MAX + 1);
        for (int i = 0; i < len; i++)
            junk[i] = (uint8_t)(x = (x * 75 + 74) % 65537);
        bt_link_rx(&b, junk, len);
    }
    CHECK(!b.classic, "noise changes nothing");
}
