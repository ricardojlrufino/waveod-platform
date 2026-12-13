/*
 * The talk with the GP-150's Bluetooth SoC: frames and messages only, no hardware (bt.c moves them by SPI; the host
 * tests run this file). Format and rules: fx-studio devices/fx-valeton-gp150/fw_waveod_port/docs/bluetooth.md.
 */
#pragma once

#include <stdint.h>

#define BT_FRAME_MAX 170        /* of a transfer, after its u16 length */
#define BT_REPEAT_MS 500        /* a switch the module has not confirmed is asked again */
#define BT_ACK_MS    300        /* a frame without ACK is given up; the request comes again by BT_REPEAT_MS */
#define BT_ACKS      4

enum bt_state { BT_OFF, BT_ASKED, BT_ON, BT_LINKED };

struct bt_link {
    uint8_t want;                       /* the BT key */
    uint8_t classic, ble, client;       /* as the module last reported them */
    uint8_t id, waiting;                /* of the last data frame sent; waiting = its id until the ACK */
    uint8_t ack[BT_ACKS], acks;         /* ids of the module's frames still to confirm */
    uint8_t hello, force;               /* the boot query to send; bits 0 / 1: classic / BLE switch to send now */
    uint32_t sent_at, asked_at[2];
};

void bt_link_init(struct bt_link *b);
void bt_link_want(struct bt_link *b, int on);
/* a frame from the module (without the u16 length) */
void bt_link_rx(struct bt_link *b, const uint8_t *frame, int n);
/* the next frame for the module into out (BT_FRAME_MAX bytes): its length, or 0 when there is nothing to send */
int bt_link_tx(struct bt_link *b, uint8_t *out, uint32_t now_ms);
enum bt_state bt_link_state(const struct bt_link *b);
