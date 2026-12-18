// O que as telas têm em comum: cores, fontes e peças.
#pragma once
#include <lvgl.h>
#include <string.h>

#include "catalog.h"
#include "icons.h"

LV_IMAGE_DECLARE(icon_wifi_20);
LV_IMAGE_DECLARE(icon_gear_20);
LV_FONT_DECLARE(gp_bold_13)
LV_FONT_DECLARE(gp_text_15)
LV_FONT_DECLARE(gp_bold_16)
LV_FONT_DECLARE(gp_value_20)
LV_FONT_DECLARE(gp_title_27)
LV_FONT_DECLARE(gp_hero_58)

// As cores da tela da pedaleira (waveod: gp_ui.c).
static constexpr uint32_t C_BG = 0x0A0A09, C_LINE = 0x1F1E1C, C_TRACK = 0x22211F, C_BORDER = 0x2E2D2A,
                          C_DIM = 0x4A4844, C_OFF = 0x5E5C57, C_LABEL = 0x8A8780, C_TEXT = 0xEDEBE6,
                          C_GOOD = 0x75DF8F, C_CLIP = 0xFB5855, C_ACC = 0x4C8DFF;
static const struct { const char *tab, *name; uint32_t color; uint8_t icon; } cat[CAT_MENUS] = {
    {"PRE", "Pre", 0x17D0D8, ICON_DYN},        {"WAH", "Wah", 0xFE93A4, ICON_WAH},
    {"DRV", "Drive", 0xFF958D, ICON_DRV},      {"NS", "NS", 0xF4A25C, ICON_AMP},
    {"AMP", "Amp", 0xF4A25C, ICON_AMP},        {"NR", "Gate", 0x17D0D8, ICON_DYN},
    {"CAB", "Cab", 0xD1B64A, ICON_CAB},        {"EQ", "EQ", 0x80CD82, ICON_EQ},
    {"MOD", "Modulation", 0xC4A4FE, ICON_MOD}, {"DLY", "Delay", 0x73BDFF, ICON_DLY},
    {"RVB", "Reverb", 0x36D2BA, ICON_RVB},     {"VOL", "Volume", 0xB5C159, ICON_VOL}};

static constexpr int W = 480, H = 320;

// ---- Peças -----------------------------------------------------------------

static lv_color_t rgb(uint32_t c) { return lv_color_hex(c); }

[[maybe_unused]] static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
  return o;
}

[[maybe_unused]] static lv_obj_t *rect(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color) {
  lv_obj_t *o = box(parent, x, y, w, h);
  lv_obj_set_style_bg_color(o, rgb(color), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  return o;
}

[[maybe_unused]] static lv_obj_t *frame(lv_obj_t *parent, int x, int y, int w, int h, uint32_t border = C_BORDER, int radius = 5) {
  lv_obj_t *o = rect(parent, x, y, w, h, C_BG);
  lv_obj_set_style_border_width(o, 1, 0);
  lv_obj_set_style_border_color(o, rgb(border), 0);
  lv_obj_set_style_radius(o, radius, 0);
  return o;
}

[[maybe_unused]] static void onTap(lv_obj_t *o, lv_event_cb_t cb, int arg = 0) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, (void *)(intptr_t)arg);
}

[[maybe_unused]] static lv_obj_t *button(lv_obj_t *parent, int x, int y, int w, int h, lv_event_cb_t cb, int arg = 0) {
  lv_obj_t *o = frame(parent, x, y, w, h);
  lv_obj_set_style_bg_color(o, rgb(C_BORDER), LV_STATE_PRESSED);
  onTap(o, cb, arg);
  return o;
}

[[maybe_unused]] static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text = "") {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, rgb(color), 0);
  lv_label_set_text(l, text);
  return l;
}

[[maybe_unused]] static lv_obj_t *at(lv_obj_t *parent, int x, int y, const lv_font_t *font, uint32_t color, const char *text = "") {
  lv_obj_t *l = label(parent, font, color, text);
  lv_obj_set_pos(l, x, y);
  return l;
}

[[maybe_unused]] static lv_obj_t *in(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text = "") {
  lv_obj_t *l = label(parent, font, color, text);
  lv_obj_center(l);
  return l;
}

[[maybe_unused]] static lv_obj_t *icon(lv_obj_t *parent, const lv_image_dsc_t *src, uint32_t color) {
  lv_obj_t *o = lv_image_create(parent);
  lv_image_set_src(o, src);
  lv_obj_set_style_image_recolor(o, rgb(color), 0);
  lv_obj_set_style_image_recolor_opa(o, LV_OPA_COVER, 0);
  lv_obj_center(o);
  return o;
}

[[maybe_unused]] static lv_obj_t *chevron(lv_obj_t *parent, int size, bool right) {
  static const lv_point_precise_t L[2][3] = {{{6, 0}, {0, 6}, {6, 12}}, {{0, 0}, {6, 6}, {0, 12}}};
  static const lv_point_precise_t S[2][3] = {{{4, 0}, {0, 4}, {4, 8}}, {{0, 0}, {4, 4}, {0, 8}}};
  lv_obj_t *l = lv_line_create(parent);
  lv_line_set_points(l, (size > 4 ? L : S)[right], 3);
  lv_obj_set_style_line_width(l, 2, 0);
  lv_obj_set_style_line_color(l, rgb(C_LABEL), 0);
  lv_obj_center(l);
  return l;
}

// Só o que difere, para não redesenhar o resto.
[[maybe_unused]] static void setText(lv_obj_t *l, const char *text) {
  if (strcmp(lv_label_get_text(l), text)) lv_label_set_text(l, text);
}
[[maybe_unused]] static bool differs(lv_color_t a, uint32_t b) { return lv_color_to_u32(a) != lv_color_to_u32(rgb(b)); }
[[maybe_unused]] static void setColor(lv_obj_t *l, uint32_t c) {
  if (differs(lv_obj_get_style_text_color(l, LV_PART_MAIN), c)) lv_obj_set_style_text_color(l, rgb(c), 0);
}
[[maybe_unused]] static void setBg(lv_obj_t *o, uint32_t c) {
  if (differs(lv_obj_get_style_bg_color(o, LV_PART_MAIN), c)) lv_obj_set_style_bg_color(o, rgb(c), 0);
}
[[maybe_unused]] static void setBorder(lv_obj_t *o, uint32_t c) {
  if (differs(lv_obj_get_style_border_color(o, LV_PART_MAIN), c)) lv_obj_set_style_border_color(o, rgb(c), 0);
}
[[maybe_unused]] static void setInk(lv_obj_t *o, uint32_t c) {
  if (differs(lv_obj_get_style_image_recolor(o, LV_PART_MAIN), c)) lv_obj_set_style_image_recolor(o, rgb(c), 0);
}
[[maybe_unused]] static void show(lv_obj_t *o, bool yes) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) != yes) return;
  if (yes) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}
[[maybe_unused]] static bool visible(lv_obj_t *o) { return !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN); }

[[maybe_unused]] static lv_obj_t *layer() {                  // cobre a tela e segura os toques
  lv_obj_t *o = rect(lv_screen_active(), 0, 0, W, H, C_BG);
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  return o;
}
