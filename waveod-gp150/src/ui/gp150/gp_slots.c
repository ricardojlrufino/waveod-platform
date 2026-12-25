/* See gp_slots.h. */
#include "ui/gp150/gp_slots.h"
#include "fw/crc32.h"
#include "platform/flash.h"
#include <string.h>

#define MAGIC 0x4C535657u                       /* "WVSL" */

static uint32_t base(int i) { return GP_SLOTS_AT + (uint32_t)i * GP_SLOT_SIZE; }
uint32_t gp_slot_at(int i) { return base(i) + FLASH_SECTOR_SIZE; }
const uint8_t *gp_slot_data(int i) { return flash_ptr(gp_slot_at(i), GP_SLOT_DATA); }

const struct gp_slot *gp_slot(int i)
{
    if (i < 0 || i >= GP_SLOTS)
        return 0;
    const struct gp_slot *h = (const struct gp_slot *)flash_ptr(base(i), sizeof *h);
    const uint8_t *d = gp_slot_data(i);
    if (!h || !d || h->magic != MAGIC || !h->len || h->len > GP_SLOT_DATA || h->name[15] || crc32(0, d, h->len) != h->crc)
        return 0;
    return h;
}

int gp_slot_erase(int i)
{
    if (i < 0 || i >= GP_SLOTS)
        return -1;
    return flash_erase_sector(base(i));         /* without its header the slot is empty */
}

int gp_slot_write(int i, const char name[16], const uint8_t *data, uint32_t len)
{
    if (!len || len > GP_SLOT_DATA || gp_slot_erase(i))
        return -1;
    for (uint32_t at = 0; at < GP_SLOT_DATA; at += FLASH_SECTOR_SIZE)
        if (flash_erase_sector(gp_slot_at(i) + at))
            return -1;
    if (flash_program(gp_slot_at(i), data, len))
        return -1;
    struct gp_slot h = { MAGIC, len, crc32(0, data, len), { 0 } };
    memcpy(h.name, name, 15);
    return flash_program(base(i), &h, sizeof h);
}
