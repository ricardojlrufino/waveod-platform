/*
 * platform/flash.h on the GP-150, for the preset store and the VFX slots only: reads through the XIP map (non-cacheable, system.c),
 * erase and program by FlexSPI IP commands (qme200/flexspi.c, code in the ITCM), and nothing outside those
 * areas. fx.c has set the controller to the chip's 16 MB before this is used.
 */
#include "board/gp150/rt1062/board.h"
#include "engine/gp150/vfx.h"
#include "platform/flash.h"
#include "platform/safety.h"
#include "ui/gp150/gp_presets.h"
#include "ui/gp150/gp_slots.h"

#define XIP 0x60000000u

static int inside(uint32_t offset, uint32_t len)
{
    _Static_assert(VFX_AT == GP_STORE_AT + GP_STORE_SIZE, "one area");
    _Static_assert(GP_SLOTS_AT >= VFX_END, "after the VFX slots");
    if (offset >= GP_SLOTS_AT && offset <= GP_SLOTS_AT + GP_SLOTS_SIZE)
        return len <= GP_SLOTS_AT + GP_SLOTS_SIZE - offset;
    return offset >= GP_STORE_AT && offset <= VFX_END && len <= VFX_END - offset;
}

const uint8_t *flash_ptr(uint32_t offset, uint32_t len)
{
    return inside(offset, len) ? (const uint8_t *)(uintptr_t)(XIP + offset) : 0;
}

int flash_erase_sector(uint32_t offset)
{
    if (!inside(offset, FLASH_SECTOR_SIZE) || (offset & (FLASH_SECTOR_SIZE - 1)))
        return -1;
    safety_feed();                          /* an erase can take a few hundred ms */
    if (flexspi_erase_4k(offset))
        return -1;
    const uint8_t *p = flash_ptr(offset, FLASH_SECTOR_SIZE);
    for (uint32_t i = 0; i < FLASH_SECTOR_SIZE; i++)
        if (p[i] != 0xff)
            return -1;
    return 0;
}

int flash_program(uint32_t offset, const void *data, uint32_t len)
{
    if (!inside(offset, len))
        return -1;
    const uint8_t *src = data;
    for (uint32_t done = 0; done < len;) {
        uint32_t at = offset + done, n = FLASH_PAGE_SIZE - (at & (FLASH_PAGE_SIZE - 1));
        if (n > len - done)
            n = len - done;
        safety_feed();
        if (flexspi_program_page(at, src + done, n))
            return -1;
        done += n;
    }
    const uint8_t *p = flash_ptr(offset, len);
    for (uint32_t i = 0; i < len; i++)
        if (p[i] != src[i])
            return -1;
    return 0;
}
