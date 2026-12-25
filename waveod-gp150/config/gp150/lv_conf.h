/* LVGL for the GP-150: waveod's configuration (config/lv_conf.h) with what the 320 x 240 RGB565 screen changes. */
#include_next "lv_conf.h"       /* waveOD's, further down the include path */

#ifndef GP150_LV_CONF_H
#define GP150_LV_CONF_H

#undef LV_COLOR_DEPTH
#define LV_COLOR_DEPTH 16

/* the heap, in the SDRAM on the pedal (gp150.ld) */
#undef LV_MEM_SIZE
#define LV_MEM_SIZE (512 * 1024U)
#ifndef WAVEOD_HOST
#undef LV_ATTRIBUTE_LARGE_RAM_ARRAY
#define LV_ATTRIBUTE_LARGE_RAM_ARRAY __attribute__((section(".sdram_bss")))
#endif

#undef LV_USE_CANVAS
#define LV_USE_CANVAS 0
#undef LV_USE_GRID
#define LV_USE_GRID 0

/* RGB565, the A8 icons and glyphs, ARGB8888 for layers */
#undef LV_DRAW_SW_SUPPORT_RGB565          /* the panel's format: waveod's configuration leaves it out */
#define LV_DRAW_SW_SUPPORT_RGB565 1
#undef LV_DRAW_SW_SUPPORT_RGB565A8
#define LV_DRAW_SW_SUPPORT_RGB565A8 1
#undef LV_DRAW_SW_SUPPORT_RGB888
#define LV_DRAW_SW_SUPPORT_RGB888 0
#undef LV_DRAW_SW_SUPPORT_XRGB8888
#define LV_DRAW_SW_SUPPORT_XRGB8888 0
#undef LV_DRAW_SW_SUPPORT_I1
#define LV_DRAW_SW_SUPPORT_I1 0

#undef LV_FONT_CUSTOM_DECLARE
#define LV_FONT_CUSTOM_DECLARE LV_FONT_DECLARE(gp_body_13)
#undef LV_FONT_DEFAULT
#define LV_FONT_DEFAULT &gp_body_13

#endif
