// Só o que difere do padrão do LVGL; o resto vem de lv_conf_internal.h.
#ifndef LV_CONF_H
#define LV_CONF_H
#define LV_COLOR_DEPTH 16
#ifdef ESP_PLATFORM
#define LV_USE_STDLIB_MALLOC LV_STDLIB_CUSTOM  // src/lv_spiram.c
#else
#define LV_USE_STDLIB_MALLOC LV_STDLIB_CLIB
#endif
#define LV_FONT_MONTSERRAT_14 0
#define LV_FONT_MONTSERRAT_20 1  // os símbolos do teclado
#define LV_THEME_DEFAULT_DARK 1
#define LV_FONT_CUSTOM_DECLARE LV_FONT_DECLARE(gp_text_15)
#define LV_FONT_DEFAULT &gp_text_15
#define LV_USE_QRCODE 1
#define LV_USE_LOG 0
#define LV_BUILD_EXAMPLES 0
#endif
