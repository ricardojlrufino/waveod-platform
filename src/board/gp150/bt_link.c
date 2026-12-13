/*
 * Data frame: 7F, crc7, u14 body length, u14 offset (0), id, seq (1), body. Control frame: body length 0, type in
 * byte 4 (0 = ACK), the id in byte 6. Body: flags (1), crc8 of the data, u16 length, data. Data of a message: type
 * (1 = request, 0 = the module's
 * notice, bit 3 = reply), service (1 = Bluetooth), u16 command, arguments.
 */
#include "board/gp150/bt_link.h"

#define SOF 0x7f
#define HEAD 8
#define SUB 4

enum { CMD_CLASSIC = 0x01, CMD_STATUS = 0x03, CMD_BLE_STATUS = 0x06, CMD_BLE = 0x07, CMD_CLIENT_STATUS = 0x0b,
       CMD_HELLO = 0x0e };

/* polynomial 0x31, most significant bit first, start 0 */
static uint8_t crc8(const uint8_t *p, int n)
{
    uint8_t c = 0;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = (uint8_t)(c & 0x80u ? (uint8_t)(c << 1) ^ 0x31u : (uint8_t)(c << 1));
    }
    return c;
}

static int seal(uint8_t *f, int n)
{
    f[1] = crc8(f + 2, n - 2) & 0x7f;
    return n;
}

void bt_link_init(struct bt_link *b)
{
    *b = (struct bt_link){ .hello = 1 };
}

void bt_link_want(struct bt_link *b, int on)
{
    if (b->want == !!on)
        return;
    b->want = !!on;
    b->force = 3;                       /* asked at once, whatever the module last said */
}

static void message(struct bt_link *b, const uint8_t *d, int n)
{
    /* the module's notices are type 0; bit 3 marks its reply to a command (bit 2 then says it failed) */
    if (n < 5 || d[0] & 8 || d[1] != 1 || d[3])
        return;
    /* the states are levels: classic 1 = on, 2 and up = connected (the pedal's module: 3, then 7 with a phone);
     * BLE 1 or 2 = on, 4 and up = connected (the original's LED and icon, 0x2d850) */
    if (d[2] == CMD_STATUS)
        b->classic = d[4];
    else if (d[2] == CMD_BLE_STATUS)
        b->ble = d[4];
    else if (d[2] == CMD_CLIENT_STATUS)
        b->client = d[4] != 0;
}

void bt_link_rx(struct bt_link *b, const uint8_t *f, int n)
{
    if (n < HEAD || n > BT_FRAME_MAX || f[0] != SOF || (crc8(f + 2, n - 2) & 0x7f) != f[1])
        return;
    int total = f[2] | f[3] << 7, offset = f[4] | f[5] << 7;
    if (!total) {
        if (f[4] == 0 && f[6] == b->waiting)
            b->waiting = 0;
        return;
    }
    if (total != n - HEAD || offset)    /* the messages here are short: one fragment */
        return;
    if (b->acks < BT_ACKS)
        b->ack[b->acks++] = f[6];
    for (const uint8_t *p = f + HEAD, *end = f + n; end - p >= SUB;) {
        int len = p[2] | p[3] << 8;
        if (len > end - p - SUB)
            return;
        if (!(p[0] & 1) || crc8(p + SUB, len) == p[1])
            message(b, p + SUB, len);
        p += SUB + len;
    }
}

static int data_frame(struct bt_link *b, uint8_t *out, const uint8_t *d, int n, uint32_t now_ms)
{
    b->id = (uint8_t)(b->id >= 127 ? 1 : b->id + 1);
    b->waiting = b->id;
    b->sent_at = now_ms;
    const uint8_t head[HEAD + SUB] = { SOF, 0, (uint8_t)(n + SUB), 0, 0, 0, b->id, 1, 1, crc8(d, n), (uint8_t)n, 0 };
    for (int i = 0; i < HEAD + SUB; i++)
        out[i] = head[i];
    for (int i = 0; i < n; i++)
        out[HEAD + SUB + i] = d[i];
    return seal(out, HEAD + SUB + n);
}

int bt_link_tx(struct bt_link *b, uint8_t *out, uint32_t now_ms)
{
    if (b->acks) {
        const uint8_t ack[HEAD] = { SOF, 0, 0, 0, 0, 0, b->ack[0], 0 };
        for (int i = 0; i < HEAD; i++)
            out[i] = ack[i];
        b->acks--;
        for (int i = 0; i < b->acks; i++)
            b->ack[i] = b->ack[i + 1];
        return seal(out, HEAD);
    }
    if (b->waiting && now_ms - b->sent_at < BT_ACK_MS)
        return 0;
    b->waiting = 0;
    if (b->hello) {
        b->hello = 0;
        const uint8_t d[4] = { 1, 1, CMD_HELLO, 0 };
        return data_frame(b, out, d, sizeof d, now_ms);
    }
    const uint8_t is[2] = { b->classic != 0, b->ble != 0 }, cmd[2] = { CMD_CLASSIC, CMD_BLE };
    for (int k = 0; k < 2; k++) {
        if (!(b->force & 1u << k) && (is[k] == b->want || now_ms - b->asked_at[k] < BT_REPEAT_MS))
            continue;
        b->force &= (uint8_t)~(1u << k);
        b->asked_at[k] = now_ms;
        const uint8_t d[6] = { 1, 1, cmd[k], 0, b->want, 0 };
        return data_frame(b, out, d, sizeof d, now_ms);
    }
    return 0;
}

enum bt_state bt_link_state(const struct bt_link *b)
{
    if (!b->want)
        return BT_OFF;
    if (b->client || b->classic >= 2 || b->ble >= 4)
        return BT_LINKED;
    return b->classic || b->ble ? BT_ON : BT_ASKED;
}
