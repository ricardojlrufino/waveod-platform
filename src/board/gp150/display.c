/*
 * LVGL on the GP-150's screen: LVGL draws strips of up to 48 lines, each strip is turned into the panel's column
 * order and sent by the eDMA while LVGL draws the next one. Both buffers are in the write-back OCRAM.
 */
#include "board/gp150/board.h"
#include "board/qme200/regs.h"
#include "lvgl.h"
#include "platform/safety.h"
#include "platform/time.h"
#include "ui/gp150/gp_ui.h"

#define LINES       48
#define SCB_DCCMVAC 0xe000ef68u             /* clean one D-cache line by address */

static uint16_t strip[GP_UI_W * LINES] __attribute__((aligned(32)));
static uint16_t columns[GP_UI_W * LINES] __attribute__((aligned(32)));

static void dcache_clean(const void *at, uint32_t size)
{
    __asm volatile("dsb");
    for (uint32_t a = (uint32_t)(uintptr_t)at, end = a + size; a < end; a += 32)
        R32(SCB_DCCMVAC) = a;
    __asm volatile("dsb");
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    int w = a->x2 - a->x1 + 1, h = a->y2 - a->y1 + 1;
    lcd_wait();                             /* the previous strip */
    const uint16_t *src = (const uint16_t *)px;
    for (int x = 0; x < w; x++) {
        uint16_t *to = columns + x * h;
        for (int y = 0; y < h; y++)
            to[y] = src[y * w + x];
    }
    dcache_clean(columns, (uint32_t)(w * h) * 2u);
    lcd_send(a->x1, a->y1, w, h, columns);
    safety_feed();
    lv_display_flush_ready(d);              /* the strip is free again: the DMA reads the copy */
}

/* the panel set up (lcd_init) and the SDRAM code reachable (system_memory_init) before this */
void display_init(void)
{
    lv_init();
    lv_tick_set_cb(time_ms);
    lv_display_t *d = lv_display_create(GP_UI_W, GP_UI_H);
    lv_display_set_buffers(d, strip, NULL, sizeof strip, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush);
    gp_ui_create();
}

/* draws now what changed, or the whole screen (then waits for the panel and returns the microseconds it took) */
uint32_t display_draw(int whole)
{
    uint32_t start = time_cycles();
    if (whole)
        lv_obj_invalidate(lv_screen_active());
    lv_refr_now(NULL);
    if (!whole)
        return 0;
    lcd_wait();
    return (time_cycles() - start) / 600u;
}
