/*
 * The talk with the GP-150's Bluetooth SoC: frames and messages only, no hardware (bt.c moves them by SPI; the host
 * tests run this file). Format and rules: docs/gp150/bluetooth.md.
 */
#pragma once

#include <stdint.h>

#define BT_FRAME_MAX 170        /* of a transfer, after its u16 length */
#define BT_REPEAT_MS 500        /* a switch the module has not confirmed is asked again */
#define BT_ACK_MS    300        /* a frame without ACK is given up; the request comes again by BT_REPEAT_MS */
#define BT_ACKS      4
#define BT_RESEND_MS 150        /* an editor's frame without ACK goes again: the module misses some */
#define BT_RESENDS   8
#define BT_PACKET    150        /* of the editor's channel, at most: BT_FRAME_MAX less the heads */
#define BT_PACKETS   8          /* received ones waiting for the main loop */
#define BT_CCS       32         /* control changes waiting for the main loop */

enum bt_state { BT_OFF, BT_ASKED, BT_ON, BT_LINKED };

struct bt_link {
    uint8_t want;                       /* the BT key */
    uint8_t classic, ble, client;       /* as the module last reported them */
    uint8_t id, waiting;                /* of the last data frame sent; waiting = its id until the ACK */
    uint8_t ack[BT_ACKS], acks;         /* ids of the module's frames still to confirm */
    uint8_t hello, force;               /* the boot query to send; bits 0 / 1: classic / BLE switch to send now */
    uint32_t sent_at, asked_at[2];
    uint8_t in[BT_PACKETS][1 + BT_PACKET], in_at, in_end;       /* the editor's channel: length, bytes */
    uint8_t out[BT_PACKET], out_len;    /* 0 = nothing to send there */
    uint8_t last[BT_FRAME_MAX], last_len, resent;       /* the editor's frame waiting for its ACK */
    uint8_t midi_status, midi_n, midi[2];       /* MIDI over BLE: the message being received */
    uint8_t cc[BT_CCS][2], cc_in, cc_out;       /* control changes received, any channel: number, value */
};

void bt_link_init(struct bt_link *b);
void bt_link_want(struct bt_link *b, int on);
/* a frame from the module (without the u16 length) */
void bt_link_rx(struct bt_link *b, const uint8_t *frame, int n);
/* the next frame for the module into out (BT_FRAME_MAX bytes): its length, or 0 when there is nothing to send */
int bt_link_tx(struct bt_link *b, uint8_t *out, uint32_t now_ms);
/* the next control change received over BLE; 0 = none */
int bt_link_cc(struct bt_link *b, int *cc, int *value);
/* The editor's channel (GATT service 0809, characteristic af40), packets as they are written and notified. The next one
   received: its length, 0 = none; it stands until the next call that receives or takes one. */
int bt_link_packet(struct bt_link *b, const uint8_t **packet);
int bt_link_can_say(const struct bt_link *b);
void bt_link_say(struct bt_link *b, const uint8_t *packet, int n);
int bt_link_ble_up(const struct bt_link *b);                    /* somebody is connected to the BLE side */
enum bt_state bt_link_state(const struct bt_link *b);
