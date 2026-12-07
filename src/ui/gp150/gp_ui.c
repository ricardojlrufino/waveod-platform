/* See gp_ui.h. Coordinates, colours and sizes are those of the approved drawings. */
#include "ui/gp150/gp_ui.h"
#include "ui/gp150/gp_app.h"
#include "ui/images/icons.h"
#include "ui/theme.h"

#define C_ACC    0x4C8DFF               /* the GP-150's accent, in place of waveod's amber */
#define C_WHITE  0xFFFFFF
#define SLOTS    11
#define CELL_W   107
#define METERS   30

LV_FONT_DECLARE(gp_tag_10)
LV_FONT_DECLARE(gp_label_11)
LV_FONT_DECLARE(gp_body_13)
LV_FONT_DECLARE(gp_bold_13)
LV_FONT_DECLARE(gp_text_15)
LV_FONT_DECLARE(gp_bold_16)
LV_FONT_DECLARE(gp_value_25)
LV_FONT_DECLARE(gp_title_27)
LV_FONT_DECLARE(gp_hero_58)

/* the places of the chain; block = which of the four effects sits there, -1 = not available yet */
static const struct { const char *tab; uint32_t color; int8_t block; } slot[SLOTS] = {
    { "DYN", 0x17D0D8, -1 }, { "DYN", 0x17D0D8, -1 }, { "WAH", 0xFE93A4, -1 }, { "DRV", 0xFF958D, 0 },
    { "AMP", 0xF4A25C, -1 }, { "CAB", 0xD1B64A, -1 }, { "EQ", 0x80CD82, -1 }, { "MOD", 0xC4A4FE, 1 },
    { "DLY", 0x73BDFF, 2 }, { "RVB", 0x36D2BA, 3 }, { "VOL", 0xB5C159, -1 },
};
static const int8_t block_slot[GP_BLOCKS] = { 3, 7, 8, 9 };

struct cell { lv_obj_t *label, *tag, *value, *track, *fill; };

static struct {
    lv_obj_t *home, *edit;
    lv_obj_t *meter[2][METERS], *dsp;
    int lit[2];
    /* home */
    lv_obj_t *volume, *chip[SLOTS], *chip_text[SLOTS], *sub, *bench, *warning;
    struct cell knob[3];
    /* edit */
    lv_obj_t *title, *tab[SLOTS], *tab_bar[SLOTS], *mark, *badge, *badge_text, *model, *arrow, *on, *on_text;
    lv_obj_t *active;
    struct cell param[2][3];
    /* on top */
    lv_obj_t *focus, *hold;
} ui;

/* ---- pieces ---------------------------------------------------------------------------------------------- */

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *rect(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color)
{
    lv_obj_t *o = box(parent, x, y, w, h);
    lv_obj_set_style_bg_color(o, rgb(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

static lv_obj_t *frame(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color, int radius)
{
    lv_obj_t *o = box(parent, x, y, w, h);
    lv_obj_set_style_border_width(o, 1, 0);
    lv_obj_set_style_border_color(o, rgb(color), 0);
    lv_obj_set_style_bg_color(o, rgb(C_BG), 0);
    lv_obj_set_style_radius(o, radius, 0);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, rgb(color), 0);
    lv_label_set_text(l, text);
    return l;
}

static lv_obj_t *at(lv_obj_t *parent, int x, int y, const lv_font_t *font, uint32_t color, const char *text)
{
    lv_obj_t *l = label(parent, font, color, text);
    lv_obj_set_pos(l, x, y);
    return l;
}

/* right edge at `right` */
static lv_obj_t *at_right(lv_obj_t *parent, int right, int y, const lv_font_t *font, uint32_t color, const char *text)
{
    lv_obj_t *l = label(parent, font, color, text);
    lv_obj_align(l, LV_ALIGN_TOP_RIGHT, right - GP_UI_W, y);
    return l;
}

/* centred in its parent */
static lv_obj_t *in(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text)
{
    lv_obj_t *l = label(parent, font, color, text);
    lv_obj_center(l);
    return l;
}

static void icon(lv_obj_t *parent, const lv_image_dsc_t *src, uint32_t color)
{
    lv_obj_t *o = lv_image_create(parent);
    lv_image_set_src(o, src);
    lv_obj_set_style_image_recolor(o, rgb(color), 0);
    lv_obj_set_style_image_recolor_opa(o, LV_OPA_COVER, 0);
    lv_obj_center(o);
}

/* ---- changes: only what differs, so that nothing else is redrawn ----------------------------------------- */

static void set_text(lv_obj_t *l, const char *text)
{
    if (lv_strcmp(lv_label_get_text(l), text))
        lv_label_set_text(l, text);
}

static int differs(lv_color_t a, uint32_t b) { return lv_color_to_u32(a) != lv_color_to_u32(rgb(b)); }

static void set_color(lv_obj_t *l, uint32_t color)
{
    if (differs(lv_obj_get_style_text_color(l, 0), color))
        lv_obj_set_style_text_color(l, rgb(color), 0);
}

static void set_bg(lv_obj_t *o, uint32_t color)
{
    if (differs(lv_obj_get_style_bg_color(o, 0), color))
        lv_obj_set_style_bg_color(o, rgb(color), 0);
}

static void set_border(lv_obj_t *o, uint32_t color)
{
    if (differs(lv_obj_get_style_border_color(o, 0), color))
        lv_obj_set_style_border_color(o, rgb(color), 0);
}

static void set_opa(lv_obj_t *o, lv_opa_t opa)
{
    if (lv_obj_get_style_bg_opa(o, 0) != opa)
        lv_obj_set_style_bg_opa(o, opa, 0);
}

static void set_width(lv_obj_t *o, int w)
{
    if (lv_obj_get_style_width(o, 0) != w)
        lv_obj_set_width(o, w);
}

static void show(lv_obj_t *o, int yes)
{
    if (yes == lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN))
        lv_obj_update_flag(o, LV_OBJ_FLAG_HIDDEN, !yes);
}

/* ---- construction ---------------------------------------------------------------------------------------- */

static void cell_create(struct cell *c, lv_obj_t *parent, int x, int y, int h)
{
    c->label = at(parent, x + 9, y + 6, &gp_label_11, C_LABEL, "");
    lv_label_set_long_mode(c->label, LV_LABEL_LONG_CLIP);
    lv_obj_set_size(c->label, CELL_W - 36, 14);
    c->tag = at_right(parent, x + CELL_W - 9, y + 6, &gp_label_11, C_OFF, "");
    c->value = at(parent, x + 9, y + 21, &gp_value_25, C_TEXT, "");
    c->track = rect(parent, x + 9, y + h - 10, CELL_W - 18, 3, C_TRACK);
    c->fill = rect(parent, x + 9, y + h - 10, 1, 3, C_ACC);
}

static void home_create(lv_obj_t *p)
{
    lv_obj_t *o = frame(p, 2, 2, 28, 27, C_BORDER_OFF, 3);
    icon(o, &icon_menu, C_TEXT);
    o = frame(p, 31, 2, 28, 27, C_BORDER_OFF, 3);
    icon(o, &icon_mode_preset, C_WHITE);
    frame(p, 60, 2, 203, 27, C_BORDER_OFF, 3);
    at(p, 66, 5, &gp_bold_16, C_ACC, "01A");
    at(p, 93, 6, &gp_text_15, C_TEXT, "GP-150 waveOD");
    at_right(p, 257, 3, &gp_tag_10, C_OFF, "120 BPM");
    ui.volume = at_right(p, 257, 15, &gp_tag_10, C_LABEL, "");
    at(p, 269, 8, &gp_bold_13, C_OFF, "BT");
    o = frame(p, 290, 2, 28, 27, C_BORDER_OFF, 3);
    icon(o, &icon_save_20, C_OFF);

    for (int i = 0; i < SLOTS; i++) {
        ui.chip[i] = frame(p, 3 + i * 29, 43, 26, 24, C_BORDER_OFF, 3);
        ui.chip_text[i] = in(ui.chip[i], &gp_tag_10, C_OFF, slot[i].tab);
        if (slot[i].block < 0) {
            set_border(ui.chip[i], C_LINE);
            set_color(ui.chip_text[i], C_DIM);
        }
    }
    rect(p, 0, 76, GP_UI_W, 1, C_LINE);
    at(p, 8, 92, &gp_hero_58, C_ACC, "01A");
    at(p, 98, 94, &gp_title_27, C_TEXT, "GP-150 waveOD");
    ui.sub = at(p, 99, 126, &gp_body_13, C_LABEL, "");
    for (int k = 0; k < 4; k++)         /* the scenes: only the first so far */
        rect(p, 99 + k * 20, 149, 15, 4, k ? C_TRACK : C_ACC);
    ui.bench = at_right(p, 312, 160, &gp_tag_10, C_OFF, "");
    ui.warning = at(p, 8, 160, &gp_tag_10, C_CLIP, "");
    rect(p, 0, 176, GP_UI_W, 1, C_LINE);
    for (int k = 0; k < 3; k++) {
        if (k)
            rect(p, k * CELL_W, 176, 1, 64, C_LINE);
        cell_create(&ui.knob[k], p, k * CELL_W, 176, 64);
    }
}

static void edit_create(lv_obj_t *p)
{
    lv_obj_t *o = frame(p, 2, 2, 33, 27, C_BORDER_OFF, 3);
    icon(o, &icon_back_18, C_TEXT);
    ui.title = at(p, 44, 8, &gp_label_11, C_LABEL, "");
    o = frame(p, 290, 2, 28, 27, C_BORDER_OFF, 3);
    in(o, &gp_bold_13, C_OFF, "C1");

    for (int i = 0; i < SLOTS; i++) {
        o = box(p, 2 + i * 29, 39, 28, 12);
        ui.tab[i] = in(o, &gp_tag_10, slot[i].block < 0 ? C_DIM : C_OFF, slot[i].tab);
        ui.tab_bar[i] = rect(p, 4 + i * 29, 53, 25, 3, C_TRACK);
    }
    ui.mark = rect(p, 4, 57, 25, 2, C_TEXT);
    rect(p, 0, 63, GP_UI_W, 1, C_LINE);

    ui.badge = frame(p, 8, 73, 33, 17, C_TEXT, 3);
    lv_obj_set_style_bg_opa(ui.badge, LV_OPA_COVER, 0);
    ui.badge_text = in(ui.badge, &gp_label_11, C_BG, "");
    ui.model = at(p, 48, 67, &gp_value_25, C_TEXT, "");
    ui.arrow = box(p, 146, 79, 11, 6);                      /* a small triangle: the model list */
    for (int i = 0; i < 6; i++)
        rect(ui.arrow, i, i, 11 - 2 * i, 1, C_LABEL);
    o = frame(p, 230, 70, 35, 23, C_BORDER_OFF, 3);
    in(o, &gp_label_11, C_DIM, "FFT");
    ui.on = frame(p, 272, 70, 41, 23, C_TEXT, 3);
    ui.on_text = in(ui.on, &gp_bold_13, C_BG, "");
    rect(p, 0, 99, GP_UI_W, 1, C_LINE);

    for (int r = 0; r < 2; r++) {
        int y = 100 + r * 70;
        for (int k = 0; k < 3; k++) {
            if (k)
                rect(p, k * CELL_W, y, 1, 70, C_LINE);
            cell_create(&ui.param[r][k], p, k * CELL_W, y, 70);
        }
        rect(p, 0, y + 69, GP_UI_W, 1, C_LINE);
    }
    ui.active = rect(p, 0, 100, 3, 69, C_ACC);
}

void gp_ui_create(void)
{
    lv_obj_t *s = lv_screen_active();
    lv_obj_set_style_bg_color(s, rgb(C_BG), 0);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
    ui.home = box(s, 0, 0, GP_UI_W, GP_UI_H);
    ui.edit = box(s, 0, 0, GP_UI_W, GP_UI_H);
    home_create(ui.home);
    edit_create(ui.edit);

    for (int m = 0; m < 2; m++) {       /* IN and OUT, then the DSP load */
        for (int i = 0; i < METERS; i++)
            ui.meter[m][i] = rect(s, (m ? 160 : 3) + i * 4, 31, 3, 3, C_TRACK);
        ui.lit[m] = 0;
    }
    rect(s, 284, 31, 33, 3, C_TRACK);
    ui.dsp = rect(s, 284, 31, 0, 3, C_TUNED);

    ui.focus = box(s, 0, 0, 32, 30);    /* E0: a fine white frame, away from its item */
    lv_obj_set_style_border_width(ui.focus, 1, 0);
    lv_obj_set_style_border_color(ui.focus, rgb(C_WHITE), 0);
    lv_obj_set_style_radius(ui.focus, 5, 0);
    lv_obj_set_style_outline_width(ui.focus, 1, 0);
    lv_obj_set_style_outline_color(ui.focus, rgb(C_WHITE), 0);
    lv_obj_set_style_outline_opa(ui.focus, LV_OPA_50, 0);
    ui.hold = rect(s, 0, 0, 0, 3, C_WHITE);
}

/* ---- showing the state ----------------------------------------------------------------------------------- */

/* ON / OFF for a switch, one decimal when the steps are smaller than one */
static void value_text(char *to, size_t n, const struct gp_param *p)
{
    if (p->min == 0.0f && p->max == 1.0f && p->step == 1.0f) {
        lv_snprintf(to, n, "%s", p->value >= 0.5f ? "ON" : "OFF");
        return;
    }
    int tenths = p->step < 0.999f;
    int v = (int)(p->value * (tenths ? 10.0f : 1.0f) + (p->value < 0.0f ? -0.5f : 0.5f));
    if (tenths)
        lv_snprintf(to, n, "%s%d.%d", v < 0 ? "-" : "", LV_ABS(v) / 10, LV_ABS(v) % 10);
    else
        lv_snprintf(to, n, "%d", v);
}

/* parameter k of the block in a cell; the names in capitals, as drawn */
static void cell_show(struct cell *c, int block, int k, const char *tag, int active)
{
    char name[20] = "", value[12] = "";
    int width = 0, used = k < gp_fx_params(block);
    if (used) {
        struct gp_param p;
        gp_fx_param(block, k, &p);
        for (int i = 0; i < (int)sizeof name - 1 && p.name[i]; i++)
            name[i] = p.name[i] >= 'a' && p.name[i] <= 'z' ? (char)(p.name[i] - 32) : p.name[i];
        value_text(value, sizeof value, &p);
        width = (int)((float)(CELL_W - 18) * (p.value - p.min) / (p.max - p.min) + 0.5f);
    }
    set_text(c->label, name);
    set_text(c->tag, used ? tag : "");
    set_text(c->value, value);
    set_color(c->label, active ? C_LABEL : C_OFF);
    set_color(c->value, active ? C_TEXT : C_LABEL);
    show(c->track, used);
    show(c->fill, used);
    set_width(c->fill, LV_CLAMP(0, width, CELL_W - 18));
    set_bg(c->fill, active ? C_ACC : C_OFF);
}

static void home_show(void)
{
    char text[40];
    int loaded = gp_state.loaded;
    lv_snprintf(text, sizeof text, "VOL %u", (unsigned)((gp_status.volume * 100 + 127) / 255));
    set_text(ui.volume, text);
    for (int b = 0; b < GP_BLOCKS; b++) {
        int i = block_slot[b], lit = b == loaded && gp_state.on;
        set_border(ui.chip[i], lit ? slot[i].color : C_BORDER_OFF);
        set_bg(ui.chip[i], slot[i].color);
        set_opa(ui.chip[i], lit ? LV_OPA_COVER : LV_OPA_TRANSP);
        set_color(ui.chip_text[i], lit ? C_BG : C_OFF);
    }
    set_text(ui.sub, gp_state.on ? gp_fx_name(loaded) : "Nenhum efeito ligado");
    lv_snprintf(text, sizeof text, "%u ms", (unsigned)gp_status.redraw_ms);
    set_text(ui.bench, text);
    set_text(ui.warning, gp_status.crash ? gp_status.crash : !gp_status.audio_running ? "ÁUDIO PARADO"
             : !gp_status.outputs_released ? "SAÍDA MUDA" : "");
    for (int k = 0; k < 3; k++)
        cell_show(&ui.knob[k], loaded, k, gp_fx_tab(loaded), 1);
}

static void edit_show(void)
{
    char text[48];
    int block = gp_state.block, i = block_slot[block], rows = gp_app_rows();
    int row = gp_state.focus >= EDIT_ROW ? gp_state.focus - EDIT_ROW : gp_state.row;
    int page = row / 2;
    lv_snprintf(text, sizeof text, "EDIT · SÉRIE · %d · PÁG %d/%d", i + 1, page + 1, (rows + 1) / 2);
    set_text(ui.title, text);
    for (int b = 0; b < GP_BLOCKS; b++) {
        int j = block_slot[b], lit = b == gp_state.loaded && gp_state.on;
        set_color(ui.tab[j], lit ? C_TEXT : C_OFF);
        set_bg(ui.tab_bar[j], lit ? slot[j].color : C_TRACK);
    }
    lv_obj_set_x(ui.mark, 4 + i * 29);

    int on = block == gp_state.loaded && gp_state.on;
    set_bg(ui.badge, slot[i].color);
    set_border(ui.badge, slot[i].color);
    set_text(ui.badge_text, slot[i].tab);
    set_text(ui.model, gp_fx_name(block));
    lv_obj_update_layout(ui.model);
    lv_obj_set_x(ui.arrow, 48 + lv_obj_get_width(ui.model) + 7);
    set_border(ui.on, slot[i].color);
    set_bg(ui.on, slot[i].color);
    set_opa(ui.on, on ? LV_OPA_COVER : LV_OPA_TRANSP);
    set_text(ui.on_text, on ? "ON" : "OFF");
    set_color(ui.on_text, on ? C_BG : slot[i].color);

    for (int r = 0; r < 2; r++)
        for (int k = 0; k < 3; k++)
            cell_show(&ui.param[r][k], block, 6 * page + 3 * r + k, "", 2 * page + r == gp_state.row);
    show(ui.active, gp_state.row / 2 == page);
    lv_obj_set_y(ui.active, 100 + (gp_state.row % 2) * 70);
}

static lv_area_t focus_area(void)
{
    int f = gp_state.focus;
#define AREA(x, y, w, h) ((lv_area_t){ (x), (y), (w), (h) })     /* here: x, y, width, height */
    if (gp_state.screen == GP_HOME) {
        if (f == HOME_MENU)
            return AREA(1, 1, 30, 29);
        if (f == HOME_PRESET)
            return AREA(59, 1, 205, 29);
        return AREA(block_slot[f - HOME_BLOCK] * 29, 40, 32, 30);
    }
    if (f == EDIT_BACK)
        return AREA(1, 1, 35, 29);
    if (f >= EDIT_TAB && f < EDIT_TAB + GP_BLOCKS)
        return AREA(1 + block_slot[f - EDIT_TAB] * 29, 37, 31, 25);
    if (f == EDIT_MODEL)
        return AREA(4, 67, lv_obj_get_x(ui.arrow) + 11 + 7 - 4, 29);
    if (f == EDIT_ON)
        return AREA(269, 67, 47, 29);
    return AREA(5, 101 + ((f - EDIT_ROW) % 2) * 70, 310, 67);
#undef AREA
}

static void meters_show(void)
{
    const int want[2] = { gp_status.meter_in, gp_status.meter_out };
    for (int m = 0; m < 2; m++)
        while (ui.lit[m] != want[m]) {
            int i = ui.lit[m] < want[m] ? ui.lit[m]++ : --ui.lit[m];
            lv_obj_set_style_bg_color(ui.meter[m][i], rgb(i < want[m] ? C_TUNED : C_TRACK), 0);
        }
    set_width(ui.dsp, (int)LV_MIN(gp_status.dsp * 33 / 100, 33));
}

void gp_ui_show(void)
{
    int home = gp_state.screen == GP_HOME;
    show(ui.home, home);
    show(ui.edit, !home);
    if (home)
        home_show();
    else
        edit_show();
    meters_show();

    static lv_area_t shown;
    lv_obj_update_layout(ui.edit);      /* the model's frame follows its arrow */
    lv_area_t a = focus_area();
    if (a.x1 != shown.x1 || a.y1 != shown.y1 || a.x2 != shown.x2 || a.y2 != shown.y2) {
        shown = a;
        lv_obj_set_pos(ui.focus, a.x1, a.y1);
        lv_obj_set_size(ui.focus, a.x2, a.y2);
        lv_obj_set_pos(ui.hold, a.x1, a.y1 + a.y2 + 2);
    }
    set_width(ui.hold, a.x2 * gp_state.hold / 100);
}
