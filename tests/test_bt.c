/*
 * The GP-150's Bluetooth link (board/gp150/bt_link.c). The frames expected here were taken from the V1.1.1 app
 * running in emulation with the module simulated, and the module's from the pedal's own SPI, 2026-12-12
 * (fx-studio .../fw_waveod_port/docs/bluetooth.md).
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

static int is_command(const uint8_t *f, int n, int cmd, int on)
{
    return n == 18 && f[12] == 1 && f[13] == 1 && f[14] == cmd && f[16] == on;
}

void test_bt(void)
{
    struct bt_link b;
    uint8_t f[BT_FRAME_MAX];
    int n;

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
