/*
 * The user's cabinet responses and NAM captures, sent from the computer (tools/gp150/slots.py) and kept in the
 * flash after the VFX slots, an area the original leaves erased.
 *
 * A slot is 3 sectors: a header sector (struct gp_slot, written last: a half-written slot reads as empty) and
 * 8 KB of data. Slots 0..19 hold responses as the cabinet bank does (2048 int32 of 24-bit values at 48 kHz),
 * 20..39 NAM captures (nam/capture.h).
 */
#pragma once

#include <stdint.h>

#define GP_SLOTS_AT    0xeb0000u
#define GP_SLOT_SIZE   0x3000u
#define GP_SLOT_DATA   0x2000u
#define GP_IR_SLOTS    20
#define GP_NAM_SLOTS   20
#define GP_SLOTS       (GP_IR_SLOTS + GP_NAM_SLOTS)
#define GP_SLOTS_SIZE  (GP_SLOTS * GP_SLOT_SIZE)

struct gp_slot { uint32_t magic, len, crc; char name[16]; };

/* the header of a slot with sound contents, or 0 */
const struct gp_slot *gp_slot(int i);
const uint8_t *gp_slot_data(int i);             /* mapped: GP_SLOT_DATA bytes */
uint32_t gp_slot_at(int i);                     /* its data in the flash */
int gp_slot_write(int i, const char name[16], const uint8_t *data, uint32_t len);       /* 0 = done */
int gp_slot_erase(int i);
