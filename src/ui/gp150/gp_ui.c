/* See gp_ui.h. Coordinates, colours and sizes are those of the approved drawings. */
#include "ui/gp150/gp_ui.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_midi.h"
#include "ui/gp150/gp_eq.h"
#include "ui/gp150/gp_battery.h"
#include "ui/gp150/gp_looper.h"
#include "engine/looper.h"
#include "dsp/global_eq.h"
#include "ui/i18n.h"
#include "ui/images/icons.h"
#include "ui/theme.h"
#include "waveod_version.h"
#include <string.h>

/* The GP-150's own palette: the colours of its approved drawings. waveod's (ui/theme.h) are roles of the theme
   chosen since v0.3, which this screen does not have. */
#undef C_BG
#undef C_LINE
#undef C_OFF
#undef C_TEXT
#undef C_TUNED
#undef C_CLIP
#define C_BG          0x0A0A09
#define C_LINE        0x1F1E1C
#define C_TRACK       0x22211F
#define C_BORDER_OFF  0x2E2D2A
#define C_DIM         0x4A4844
#define C_OFF         0x5E5C57
#define C_LABEL       0x8A8780
#define C_TEXT        0xEDEBE6
#define C_TUNED       0x75DF8F
#define C_CLIP        0xFB5855
#define C_ACC    0x4C8DFF               /* the accent, in place of waveod's amber */
#define C_WHITE  0xFFFFFF
#define C_STOMP  0xF2B544               /* the modes of the footswitches: presets white, stomp amber, scenes purple */
#define C_SCENES 0xB48CFF
#define CELL_W   107
#define METERS   30
/* the edit screen: the whole chain in two rows of six, from IN to OUT */
#define CHIP_W   40
#define CHIP_H   32
#define PITCH    45
#define CHAIN_X  24
#define CHAIN_Y  39
#define CHAIN_ROW 42
/* and below the selected block: a line of controls, then three values between the page arrows */
#define BAR_Y    124
#define PARAM_Y  155
#define PARAM_X  20
#define PARAM_W  93
/* the home screen: the whole chain, two rows of six */
#define GRID_W   49
#define GRID_H   36
#define GRID_PITCH 52
#define GRID_X   5
#define GRID_Y   38
#define GRID_ROW 39
#define KNOBS_Y  182

LV_FONT_DECLARE(gp_tag_10)
LV_FONT_DECLARE(gp_label_11)
LV_FONT_DECLARE(gp_body_13)
LV_FONT_DECLARE(gp_bold_13)
LV_FONT_DECLARE(gp_text_15)
LV_FONT_DECLARE(gp_bold_16)
LV_FONT_DECLARE(gp_value_20)
LV_FONT_DECLARE(gp_value_25)
LV_FONT_DECLARE(gp_title_27)
LV_FONT_DECLARE(gp_hero_58)

/* the blocks, in the order of gp_model.h */
static const struct { const char *tab, *name; uint32_t color; uint8_t icon; } cat[GP_MENUS] = {
    { "PRE", "Pre", 0x17D0D8, ICON_DYN }, { "WAH", "Wah", 0xFE93A4, ICON_WAH }, { "DRV", "Drive", 0xFF958D, ICON_DRV },
    { "NS", "NS", 0xF4A25C, ICON_AMP }, { "AMP", "Amp", 0xF4A25C, ICON_AMP }, { "NR", "Gate", 0x17D0D8, ICON_DYN },
    { "CAB", "Cab", 0xD1B64A, ICON_CAB }, { "EQ", "EQ", 0x80CD82, ICON_EQ }, { "MOD", "Modulation", 0xC4A4FE, ICON_MOD },
    { "DLY", "Delay", 0x73BDFF, ICON_DLY }, { "RVB", "Reverb", 0x36D2BA, ICON_RVB }, { "VOL", "Volume", 0xB5C159, ICON_VOL },
};

/* the models screen: blocks, types and models side by side */
#define LIST_ROWS 7
#define LIST_Y    38
#define LIST_H    25
static int first_line(int sel, int n) { return LV_CLAMP(0, sel - LIST_ROWS / 2, n > LIST_ROWS ? n - LIST_ROWS : 0); }
static void models_create(lv_obj_t *p);
static void presets_create(lv_obj_t *p);
static void save_create(lv_obj_t *p);
static void name_create(lv_obj_t *p);
static void more_create(lv_obj_t *s);
static void battery_create(lv_obj_t *p);
static void more_show(int screen);
static void stomp_show(void);
static void scenes_show(void);
static lv_area_t more_focus(int screen, int f);
static const struct { int x, w; } column[3] = { { 3, 101 }, { 106, 90 }, { 198, 119 } };

struct cell { lv_obj_t *label, *tag, *value, *track, *fill; int bar; };

/* the list, save and name screens */
#define LIST_PRESETS 8
#define KEY_W 24
#define KEY_H 21
#define KEYS_X 4
#define KEYS_Y 87
#define KEYS_MAX 80

#define FULL_ROWS 4                     /* of three values: GP_PARAMS_MAX */
#define FULL_Y    38
#define FULL_H    50

struct strip {
    lv_obj_t *mark;                     /* home: under the block the knobs are of */
    struct { lv_obj_t *box, *icon, *text; int cat; } chip[GP_PLACES];
};

static struct {
    lv_obj_t *home, *edit, *models;
    lv_obj_t *list_title, *list_cost;
    struct { lv_obj_t *box, *icon, *text; int block; } line[3][LIST_ROWS];
    lv_obj_t *meter[2][METERS], *dsp, *dsp_track;
    int lit[2];
    /* home */
    lv_obj_t *volume, *bpm, *top_no, *top_name, *bat_body, *bat_fill, *bat_nub, *bat_text, *hero_no, *hero_name, *sub, *bench, *warning;
    lv_obj_t *home_dsp, *scene_bar[GP_SCENES];
    lv_obj_t *scenes;                   /* home, scene mode: a card a scene */
    struct { lv_obj_t *box, *key, *mark[GP_PLACES]; } card[GP_SCENES];
    struct strip home_chain;
    struct cell knob[3];
    /* edit */
    lv_obj_t *top_dsp, *controls_note;
    lv_obj_t *no, *name, *top_volume, *scene, *edit_bt, *divider, *on, *on_text, *tag, *model, *arrow, *place, *editor;
    lv_obj_t *values, *prev, *next, *hint;
    struct strip edit_chain;
    struct cell param[3];
    /* presets */
    lv_obj_t *presets, *save, *naming;
    lv_obj_t *presets_title, *home_bt;
    struct { lv_obj_t *box, *no, *text; } entry[LIST_PRESETS];
    lv_obj_t *save_title, *dest, *dest_no, *dest_name, *name_box, *name_text, *ok;
    lv_obj_t *typed, *caret, *count, *key[KEYS_MAX], *key_text[KEYS_MAX];
    int nkeys;
    /* home: the preset's big number, or in stomp mode the two footswitches */
    lv_obj_t *mode_box, *mode_line, *mode_icon, *hero, *stomp;
    struct { lv_obj_t *box, *key, *tag, *name, *bar, *state, *member[GP_FOOT_MAX]; } foot[2];
    /* menu, full editor, controls, tuner, global */
    lv_obj_t *menu, *full, *controls, *tuner, *global;
    lv_obj_t *tile[MENU_ITEMS], *tile_icon[MENU_ITEMS], *tile_text[MENU_ITEMS];
    lv_obj_t *full_title, *full_on, *full_on_text, *full_row[FULL_ROWS], *full_mark[FULL_ROWS];
    struct cell full_cell[FULL_ROWS * 3];
    struct { lv_obj_t *box, *tag, *name, *foot[2]; } member[GP_PLACES];
    lv_obj_t *note, *sharp, *octave, *needle, *hz, *cents, *reference;
    lv_obj_t *item[GLOBAL_ITEMS], *item_text[GLOBAL_ITEMS], *item_icon[GLOBAL_ITEMS];
    lv_obj_t *set_box[3], *set_name[3], *set_value[3], *set_note, *set_more;
    lv_obj_t *midi, *linked, *midi_note;
    lv_obj_t *loop, *loop_state, *loop_time, *loop_fill, *loop_item[LOOPER_ITEMS], *loop_text[LOOPER_ITEMS], *loop_value[3];
    lv_obj_t *eq, *eq_curve, *eq_on, *eq_on_text, *eq_band[EQ_ITEMS - 1], *eq_band_text[EQ_ITEMS - 1];
    lv_obj_t *eq_title, *eq_box[3], *eq_name[3], *eq_value[3];
    struct { lv_obj_t *box, *cc, *text, *scope; } midi_line[GP_LINK_SHOWN];
    struct { lv_obj_t *box, *name, *value; } field[LINK_FIELDS];
    /* on top */
    lv_obj_t *focus, *hold;
} ui;

static uint8_t built_lang;          /* the language the texts were set in */
static lv_area_t focus_shown;       /* where the E0 frame is */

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

static lv_obj_t *icon(lv_obj_t *parent, const lv_image_dsc_t *src, uint32_t color)
{
    lv_obj_t *o = lv_image_create(parent);
    lv_image_set_src(o, src);
    lv_obj_set_style_image_recolor(o, rgb(color), 0);
    lv_obj_set_style_image_recolor_opa(o, LV_OPA_COVER, 0);
    lv_obj_center(o);
    return o;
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

/* ---- the chain ------------------------------------------------------------------------------------------- */

#define TAG_LEN 8

/* the block's tag, numbered where the chain has several of its menu: "DRV", "DRV 2" */
static const char *tag_of(char tag[TAG_LEN], int block)
{
    int n = gp_app_ordinal(block);
    if (n)
        lv_snprintf(tag, TAG_LEN, "%s %d", cat[gp_fx_menu(block)].tab, n);
    else
        lv_snprintf(tag, TAG_LEN, "%s", cat[gp_fx_menu(block)].tab);
    return tag;
}

static uint32_t color_of(int block) { return cat[gp_fx_menu(block)].color; }

/* what each place holds, as shown; adding: empty places show a plus */
static void chips_show(struct strip *t, int edit)
{
    int32_t view[GP_PLACES];
    gp_app_view(view);
    for (int j = 0; j < GP_PLACES; j++) {
        int c = view[j], b = c >= 0 && gp_fx_models(c) ? c : -1, lit = b >= 0 && gp_state.on[b];
        lv_obj_t *o = t->chip[j].box, *im = t->chip[j].icon, *text = t->chip[j].text;
        int menu = c >= 0 ? gp_fx_menu(c) : -1;
        if (t->chip[j].cat != menu) {
            t->chip[j].cat = menu;
            lv_image_set_src(im, icons_20[menu < 0 ? ICON_PLUS : cat[menu].icon]);
        }
        char tag[TAG_LEN];
        set_text(text, menu < 0 ? "" : tag_of(tag, c));
        show(im, c >= 0 || edit);
        uint32_t color = menu < 0 ? C_DIM : cat[menu].color, border, fill, ink, word;
        if (edit) {                     /* filled = the selected block, a coloured frame = on */
            int sel = b >= 0 && b == gp_state.sel && !gp_state.moving;
            fill = !sel ? C_BG : lit ? color : C_BORDER_OFF;
            border = sel ? fill : lit ? color : b >= 0 ? C_BORDER_OFF : C_LINE;
            word = sel ? (lit ? C_BG : C_TEXT) : lit ? color : b >= 0 ? C_OFF : C_DIM;
            ink = word;
        } else {                        /* filled = on */
            fill = lit ? color : C_BG;
            border = lit ? color : b >= 0 ? C_BORDER_OFF : C_LINE;
            word = lit ? C_BG : b >= 0 ? C_LABEL : C_DIM;
            ink = lit ? C_BG : b >= 0 ? color : C_DIM;
        }
        set_border(o, border);
        set_bg(o, fill);
        set_opa(o, LV_OPA_COVER);
        set_color(text, word);
        if (differs(lv_obj_get_style_image_recolor(im, 0), ink))
            lv_obj_set_style_image_recolor(im, rgb(ink), 0);
    }
}

static void chip_create(struct strip *t, lv_obj_t *p, int i, int x, int y, int w, int h);

static void grid_create(struct strip *t, lv_obj_t *p)
{
    for (int i = 0; i < GP_PLACES; i++)
        chip_create(t, p, i, GRID_X + (i % 6) * GRID_PITCH, GRID_Y + (i / 6) * GRID_ROW, GRID_W, GRID_H);
    t->mark = rect(p, 0, 0, GRID_W, 2, C_TEXT);
}

static void grid_show(struct strip *t)
{
    int sel = gp_app_place(gp_state.sel);
    lv_obj_set_pos(t->mark, GRID_X + (sel % 6) * GRID_PITCH, GRID_Y + (sel / 6) * GRID_ROW + GRID_H);
    chips_show(t, 0);
}

static void chip_create(struct strip *t, lv_obj_t *p, int i, int x, int y, int w, int h)
{
    lv_obj_t *o = frame(p, x, y, w, h, C_LINE, 4);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);        /* over the line of the chain */
    t->chip[i].box = o;
    t->chip[i].icon = icon(o, icons_20[ICON_PLUS], C_DIM);
    lv_obj_align(t->chip[i].icon, LV_ALIGN_TOP_MID, 0, h < CHIP_H + 2 ? -1 : 1);
    t->chip[i].text = label(o, &gp_label_11, C_DIM, "");
    lv_obj_align(t->chip[i].text, LV_ALIGN_BOTTOM_MID, 0, h < CHIP_H + 2 ? 1 : 0);
    t->chip[i].cat = -2;
}

/* IN, along the first row, down and back to the left, along the second row, OUT */
static void chain_create(struct strip *t, lv_obj_t *p)
{
    int first = CHAIN_Y + CHIP_H / 2, second = first + CHAIN_ROW, mid = first + CHAIN_ROW / 2;
    rect(p, 20, first, 284, 1, C_BORDER_OFF);
    rect(p, 303, first, 1, mid - first, C_BORDER_OFF);
    rect(p, 10, mid, 294, 1, C_BORDER_OFF);
    rect(p, 10, mid, 1, second - mid, C_BORDER_OFF);
    rect(p, 10, second, 288, 1, C_BORDER_OFF);
    lv_obj_t *o = frame(p, 2, first - 7, 19, 15, C_BORDER_OFF, 7);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    in(o, &gp_tag_10, C_LABEL, "IN");
    o = frame(p, 294, second - 7, 24, 15, C_BORDER_OFF, 7);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    in(o, &gp_tag_10, C_LABEL, "OUT");
    for (int i = 0; i < GP_PLACES; i++)
        chip_create(t, p, i, CHAIN_X + (i % 6) * PITCH, CHAIN_Y + (i / 6) * CHAIN_ROW, CHIP_W, CHIP_H);
}

static lv_area_t chain_area(int i)
{
    return (lv_area_t){ CHAIN_X + (i % 6) * PITCH - 3, CHAIN_Y + (i / 6) * CHAIN_ROW - 3, CHIP_W + 6, CHIP_H + 6 };
}

/* ---- construction ---------------------------------------------------------------------------------------- */

static void cell_create(struct cell *c, lv_obj_t *parent, int x, int y, int w, int h, const lv_font_t *font)
{
    c->label = at(parent, x + 9, y + 6, &gp_label_11, C_LABEL, "");
    lv_label_set_long_mode(c->label, LV_LABEL_LONG_CLIP);
    lv_obj_set_size(c->label, w - (w < CELL_W ? 14 : 36), 14);
    c->tag = at_right(parent, x + w - 9, y + 6, &gp_label_11, C_OFF, "");
    c->value = at(parent, x + 9, y + (font == &gp_value_20 ? 20 : 25), font, C_TEXT, "");
    c->bar = w - 18;
    c->track = rect(parent, x + 9, y + h - 10, c->bar, 3, C_TRACK);
    c->fill = rect(parent, x + 9, y + h - 10, 1, 3, C_ACC);
}

static void home_create(lv_obj_t *p)
{
    lv_obj_t *o = frame(p, 2, 2, 28, 27, C_BORDER_OFF, 3);
    icon(o, &icon_menu, C_TEXT);
    o = ui.mode_box = frame(p, 31, 2, 28, 27, C_BORDER_OFF, 3);
    ui.mode_icon = icon(o, &icon_mode_preset, C_WHITE);
    frame(p, 60, 2, 154, 27, C_BORDER_OFF, 3);
    ui.top_no = at(p, 66, 5, &gp_bold_16, C_ACC, "");
    ui.top_name = at(p, 93, 6, &gp_text_15, C_TEXT, "");
    lv_label_set_long_mode(ui.top_name, LV_LABEL_LONG_DOT);
    lv_obj_set_size(ui.top_name, 76, 17);
    ui.bpm = at_right(p, 209, 3, &gp_tag_10, C_OFF, "");
    ui.volume = at_right(p, 209, 15, &gp_tag_10, C_LABEL, "");
    frame(p, 216, 2, 33, 27, C_BORDER_OFF, 3);
    lv_obj_t *dsp = at(p, 217, 3, &gp_tag_10, C_OFF, "DSP");
    lv_obj_set_width(dsp, 31);
    lv_obj_set_style_text_align(dsp, LV_TEXT_ALIGN_CENTER, 0);
    ui.home_dsp = at(p, 217, 15, &gp_tag_10, C_LABEL, "");
    lv_obj_set_width(ui.home_dsp, 31);
    lv_obj_set_style_text_align(ui.home_dsp, LV_TEXT_ALIGN_CENTER, 0);
    battery_create(p);
    o = frame(p, 290, 2, 28, 27, C_BORDER_OFF, 3);
    ui.home_bt = icon(o, &icon_bt_20, C_OFF);

    grid_create(&ui.home_chain, p);
    ui.mode_line = rect(p, 0, 117, GP_UI_W, 1, C_LINE);
    ui.stomp = box(p, 0, 119, GP_UI_W, KNOBS_Y - 119);
    for (int f = 0; f < 2; f++) {
        lv_obj_t *c = frame(ui.stomp, 3 + f * 159, 1, 155, 60, C_BORDER_OFF, 4);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        ui.foot[f].box = c;
        ui.foot[f].key = at(c, 8, 4, &gp_title_27, C_OFF, f ? "B" : "A");
        ui.foot[f].tag = at_right(c, 0, 0, &gp_label_11, C_OFF, "");
        lv_obj_align(ui.foot[f].tag, LV_ALIGN_TOP_RIGHT, -8, 6);
        ui.foot[f].name = at(c, 30, 24, &gp_text_15, C_OFF, "");
        lv_label_set_long_mode(ui.foot[f].name, LV_LABEL_LONG_DOT);
        lv_obj_set_size(ui.foot[f].name, 119, 18);
        for (int k = 0; k < GP_FOOT_MAX; k++)
            ui.foot[f].member[k] = at(c, 30 + k * 30, 26, &gp_bold_13, C_OFF, "");
        ui.foot[f].bar = rect(c, 8, 48, 108, 4, C_TRACK);
        ui.foot[f].state = at(c, 122, 43, &gp_label_11, C_OFF, "");
    }
    ui.scenes = box(p, 0, 119, GP_UI_W, KNOBS_Y - 119);
    for (int n = 0; n < GP_SCENES; n++) {
        lv_obj_t *c = frame(ui.scenes, 3 + n * 79, 1, 77, 60, C_BORDER_OFF, 4);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        ui.card[n].box = c;
        ui.card[n].key = at(c, 8, 4, &gp_title_27, C_OFF, "");
        lv_label_set_text_fmt(ui.card[n].key, "%c", 'A' + n);
        for (int i = 0; i < GP_PLACES; i++)     /* its blocks that are on, two rows of six in the chain's order */
            ui.card[n].mark[i] = rect(c, 8 + i % 6 * 10, 38 + i / 6 * 9, 7, 6, C_TRACK);
    }
    ui.hero = box(p, 0, 119, GP_UI_W, KNOBS_Y - 119);
    ui.hero_no = at(ui.hero, 8, 0, &gp_hero_58, C_ACC, "");
    ui.hero_name = at(ui.hero, 108, 4, &gp_title_27, C_TEXT, "");
    ui.sub = at(ui.hero, 109, 34, &gp_body_13, C_LABEL, "");
    lv_label_set_long_mode(ui.sub, LV_LABEL_LONG_DOT);
    lv_obj_set_size(ui.sub, 204, 16);
    for (int k = 0; k < GP_SCENES; k++)
        ui.scene_bar[k] = rect(ui.hero, 109 + k * 20, 53, 15, 4, C_TRACK);
    ui.bench = at_right(ui.hero, 312, 49, &gp_tag_10, C_OFF, "");
    ui.warning = at(p, 8, 168, &gp_tag_10, C_CLIP, "");
    rect(p, 0, KNOBS_Y, GP_UI_W, 1, C_LINE);
    for (int k = 0; k < 3; k++) {
        if (k)
            rect(p, k * CELL_W, KNOBS_Y, 1, GP_UI_H - KNOBS_Y, C_LINE);
        cell_create(&ui.knob[k], p, k * CELL_W, KNOBS_Y, CELL_W, GP_UI_H - KNOBS_Y, &gp_value_20);
    }
}

/* a small arrow pointing left or right, or up */
static lv_obj_t *chevron(lv_obj_t *parent, int x, int y, int size, int way)     /* 0 = left, 1 = right, 2 = up */
{
    lv_obj_t *o = box(parent, x, y, way == 2 ? 2 * size + 1 : size + 1, way == 2 ? size + 1 : 2 * size + 1);
    for (int i = 0; i <= size; i++)
        for (int side = -1; side <= 1; side += 2) {
            int across = size + side * i;
            if (way == 2)
                rect(o, across, i, 1, 2, C_LABEL);
            else
                rect(o, way ? size - i : i, across, 2, 1, C_LABEL);
        }
    return o;
}

/* the battery panel of the home bar: a cell that fills with the level, and the level below it */
static void battery_create(lv_obj_t *p)
{
    frame(p, 251, 2, 37, 27, C_BORDER_OFF, 3);
    ui.bat_body = frame(p, 257, 6, 20, 9, C_LABEL, 2);
    ui.bat_fill = rect(p, 259, 8, 0, 5, C_LABEL);
    ui.bat_nub = rect(p, 277, 8, 2, 5, C_LABEL);
    ui.bat_text = at(p, 252, 16, &gp_tag_10, C_LABEL, "");
    lv_obj_set_width(ui.bat_text, 34);
    lv_obj_set_style_text_align(ui.bat_text, LV_TEXT_ALIGN_CENTER, 0);
}

/* the level as OpenGP150 draws it: green while charging, red up to 20 %, amber up to 50 %, green above, grey while
   calibrating; "NN%+" while charging; the fill is 1 to 9 ninths of the cell */
static uint32_t battery_color(void)
{
    int pct = gp_battery_pct();
    return pct == GP_BATTERY_CALIBRATING ? C_OFF : gp_battery_charging() ? C_TUNED : pct <= 20 ? C_CLIP : pct <= 50 ? 0xF2B544 : C_TUNED;
}

static void battery_text(char *to, size_t n)
{
    int pct = gp_battery_pct();
    if (pct == GP_BATTERY_CALIBRATING)
        lv_snprintf(to, n, "--%%");
    else
        lv_snprintf(to, n, "%d%%%s", pct, gp_battery_charging() ? "+" : "");
}

static void battery_show(void)
{
    char text[8];
    uint32_t color = battery_color();
    int pct = gp_battery_pct();
    battery_text(text, sizeof text);
    set_text(ui.bat_text, text);
    set_color(ui.bat_text, color);
    lv_obj_set_style_border_color(ui.bat_body, rgb(color), 0);
    lv_obj_set_style_bg_color(ui.bat_fill, rgb(color), 0);
    lv_obj_set_style_bg_color(ui.bat_nub, rgb(color), 0);
    set_width(ui.bat_fill, pct == GP_BATTERY_CALIBRATING ? 0 : LV_CLAMP(1, 16 * pct / 100, 16));
    show(ui.bat_body, gp_status.battery_mv != 0);
}

static void edit_create(lv_obj_t *p)
{
    lv_obj_t *o = frame(p, 2, 2, 28, 26, C_BORDER_OFF, 3);
    icon(o, &icon_menu, C_TEXT);
    o = frame(p, 31, 2, 28, 26, C_BORDER_OFF, 3);
    icon(o, &icon_edit_20, C_WHITE);
    frame(p, 60, 2, 195, 26, C_BORDER_OFF, 3);
    ui.no = at(p, 65, 6, &gp_bold_16, C_ACC, "");
    ui.name = at(p, 100, 7, &gp_text_15, C_TEXT, "");
    lv_label_set_long_mode(ui.name, LV_LABEL_LONG_DOT);
    lv_obj_set_size(ui.name, 92, 17);
    frame(p, 196, 4, 56, 22, C_BORDER_OFF, 3);
    ui.top_dsp = at_right(p, 249, 4, &gp_tag_10, C_LABEL, "");
    ui.top_volume = at_right(p, 249, 15, &gp_tag_10, C_LABEL, "");
    o = frame(p, 256, 2, 31, 26, C_BORDER_OFF, 3);
    ui.scene = in(o, &gp_bold_13, C_TEXT, "A");
    o = frame(p, 289, 2, 29, 26, C_BORDER_OFF, 3);
    ui.edit_bt = icon(o, &icon_bt_20, C_OFF);

    chain_create(&ui.edit_chain, p);
    ui.divider = rect(p, 0, 118, GP_UI_W, 2, C_LINE);

    ui.on = frame(p, 5, BAR_Y, 48, 24, C_TEXT, 3);
    ui.on_text = in(ui.on, &gp_bold_13, C_BG, "");
    rect(p, 57, BAR_Y - 2, 1, 29, C_LINE);
    ui.tag = at(p, 63, BAR_Y + 5, &gp_bold_13, C_TEXT, "");
    ui.model = at(p, 96, BAR_Y + 3, &gp_text_15, C_TEXT, "");
    lv_label_set_long_mode(ui.model, LV_LABEL_LONG_DOT);
    ui.arrow = chevron(p, 160, BAR_Y + 8, 4, 1);
    ui.place = at_right(p, 265, BAR_Y + 7, &gp_label_11, C_OFF, "");
    rect(p, 269, BAR_Y - 2, 1, 29, C_LINE);
    ui.editor = frame(p, 273, BAR_Y, 42, 24, C_BORDER_OFF, 3);
    at(ui.editor, 5, 4, &gp_label_11, C_TEXT, "EDIT");
    chevron(ui.editor, 30, 8, 4, 2);
    rect(p, 0, PARAM_Y - 2, GP_UI_W, 1, C_LINE);

    ui.hint = at(p, 8, PARAM_Y + 16, &gp_body_13, C_LABEL, "");
    ui.values = box(p, 0, PARAM_Y, GP_UI_W, GP_UI_H - PARAM_Y);
    for (int k = 0; k <= 3; k++)
        rect(ui.values, PARAM_X + k * PARAM_W, 0, 1, GP_UI_H - PARAM_Y, C_LINE);
    for (int k = 0; k < 3; k++)
        cell_create(&ui.param[k], ui.values, PARAM_X + k * PARAM_W, 4, PARAM_W, 68, &gp_value_25);
    ui.prev = chevron(ui.values, 6, 35, 6, 0);
    ui.next = chevron(ui.values, GP_UI_W - 13, 35, 6, 1);
}

void gp_ui_create(void)
{
    lv_obj_t *s = lv_screen_active();
    built_lang = i18n_lang;
    focus_shown = (lv_area_t){ 0, 0, 0, 0 };
    lv_obj_set_style_bg_color(s, rgb(C_BG), 0);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
    ui.home = box(s, 0, 0, GP_UI_W, GP_UI_H);
    ui.edit = box(s, 0, 0, GP_UI_W, GP_UI_H);
    home_create(ui.home);
    edit_create(ui.edit);
    ui.models = box(s, 0, 0, GP_UI_W, GP_UI_H);
    models_create(ui.models);
    ui.presets = box(s, 0, 0, GP_UI_W, GP_UI_H);
    presets_create(ui.presets);
    ui.save = box(s, 0, 0, GP_UI_W, GP_UI_H);
    save_create(ui.save);
    ui.naming = box(s, 0, 0, GP_UI_W, GP_UI_H);
    name_create(ui.naming);
    more_create(s);

    for (int m = 0; m < 2; m++) {       /* IN and OUT, then the DSP load */
        for (int i = 0; i < METERS; i++)
            ui.meter[m][i] = rect(s, (m ? 160 : 3) + i * 4, 31, 3, 3, C_TRACK);
        ui.lit[m] = 0;
    }
    ui.dsp_track = rect(s, 284, 31, 33, 3, C_TRACK);
    ui.dsp = rect(s, 284, 31, 0, 3, C_TUNED);
    lv_obj_move_foreground(ui.global);  /* GLOBAL covers the meters */

    ui.focus = box(s, 0, 0, 32, 30);    /* E0: a fine white frame, away from its item */
    lv_obj_set_style_border_width(ui.focus, 1, 0);
    lv_obj_set_style_border_color(ui.focus, rgb(C_WHITE), 0);
    lv_obj_set_style_radius(ui.focus, 5, 0);
    lv_obj_set_style_outline_width(ui.focus, 1, 0);
    lv_obj_set_style_outline_color(ui.focus, rgb(C_WHITE), 0);
    lv_obj_set_style_outline_opa(ui.focus, LV_OPA_50, 0);
    ui.hold = rect(s, 0, 0, 0, 3, C_WHITE);
}

static void models_create(lv_obj_t *p)
{
    ui.list_title = at(p, 8, 8, &gp_label_11, C_LABEL, "");
    ui.list_cost = at_right(p, 312, 8, &gp_label_11, C_OFF, "");
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < LIST_ROWS; i++) {
            lv_obj_t *o = frame(p, column[c].x, LIST_Y + i * LIST_H, column[c].w, LIST_H - 1, C_BG, 4);
            lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
            ui.line[c][i].box = o;
            if (!c) {
                ui.line[c][i].icon = icon(o, icons_20[ICON_PLUS], C_DIM);
                lv_obj_align(ui.line[c][i].icon, LV_ALIGN_LEFT_MID, 2, 0);
            }
            ui.line[c][i].text = label(o, &gp_text_15, C_LABEL, "");
            lv_label_set_long_mode(ui.line[c][i].text, LV_LABEL_LONG_CLIP);
            lv_obj_set_size(ui.line[c][i].text, column[c].w - (c ? 8 : 28), 18);
            lv_obj_set_pos(ui.line[c][i].text, c ? 5 : 25, 2);
            ui.line[c][i].block = -1;
        }
    rect(p, 0, 216, GP_UI_W, 1, C_LINE);
    for (int c = 0; c < 3; c++)
        at(p, column[c].x + 5, 222, &gp_label_11, C_OFF, c == 0 ? T(MSG_GP150_E1_BLOCK) : c == 1 ? T(MSG_GP150_E2_TYPE) : T(MSG_GP150_E3_MODEL));
}

static void presets_create(lv_obj_t *p)
{
    ui.presets_title = at(p, 8, 8, &gp_label_11, C_LABEL, "");
    for (int i = 0; i < LIST_PRESETS; i++) {
        lv_obj_t *o = frame(p, 3, LIST_Y + i * 22, 314, 21, C_BG, 4);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        ui.entry[i].box = o;
        ui.entry[i].no = at(o, 8, 0, &gp_bold_16, C_ACC, "");
        ui.entry[i].text = at(o, 48, 1, &gp_text_15, C_LABEL, "");
    }
    rect(p, 0, 216, GP_UI_W, 1, C_LINE);
    at(p, 8, 222, &gp_label_11, C_OFF, "E1 · 10");
    at(p, 112, 222, &gp_label_11, C_OFF, "E2 · 50");
    at(p, 228, 222, &gp_label_11, C_OFF, T(MSG_GP150_E3_PRESET));
}

static void save_create(lv_obj_t *p)
{
    ui.save_title = at(p, 8, 8, &gp_label_11, C_LABEL, T(MSG_GP150_SAVE_PRESET));
    at(p, 8, 42, &gp_label_11, C_OFF, T(MSG_GP150_DESTINATION));
    ui.dest = frame(p, 8, 58, 304, 40, C_BORDER_OFF, 4);
    ui.dest_no = at(ui.dest, 10, 4, &gp_value_25, C_ACC, "");
    ui.dest_name = at(ui.dest, 70, 10, &gp_text_15, C_LABEL, "");
    at(p, 8, 112, &gp_label_11, C_OFF, T(MSG_GP150_NAME));
    ui.name_box = frame(p, 8, 128, 304, 40, C_BORDER_OFF, 4);
    ui.name_text = at(ui.name_box, 10, 4, &gp_value_25, C_TEXT, "");
    ui.ok = frame(p, 196, 180, 116, 30, C_ACC, 4);
    lv_obj_set_style_bg_color(ui.ok, rgb(C_ACC), 0);
    lv_obj_set_style_bg_opa(ui.ok, LV_OPA_COVER, 0);
    in(ui.ok, &gp_bold_16, C_BG, T(MSG_GP150_SAVE));
    rect(p, 0, 216, GP_UI_W, 1, C_LINE);
    at(p, 8, 222, &gp_label_11, C_OFF, T(MSG_GP150_E1_PRESET));
    at(p, 112, 222, &gp_label_11, C_OFF, "E2 · 10");
    at(p, 228, 222, &gp_label_11, C_OFF, T(MSG_GP150_KEY_SAVE));
}

/* the keyboard: rows of GP_KEYS_PER_ROW characters, the two words at the end are wider */
static void name_create(lv_obj_t *p)
{
    at(p, 8, 8, &gp_label_11, C_LABEL, T(MSG_GP150_PRESET_NAME));
    ui.count = at_right(p, 312, 8, &gp_label_11, C_OFF, "");
    frame(p, 8, 40, 304, 40, C_BORDER_OFF, 4);
    ui.typed = at(p, 18, 44, &gp_value_25, C_TEXT, "");
    ui.caret = rect(p, 18, 74, 10, 2, C_ACC);
    int col = 0, row = 0;
    for (ui.nkeys = 0; ui.nkeys < KEYS_MAX && gp_app_key(ui.nkeys); ui.nkeys++) {
        const char *text = gp_app_key(ui.nkeys);
        int span = text[1] ? 3 : 1;
        if (col + span > GP_KEYS_PER_ROW) {
            col = 0;
            row++;
        }
        lv_obj_t *o = frame(p, KEYS_X + col * KEY_W, KEYS_Y + row * KEY_H, span * KEY_W - 2, KEY_H - 2, C_LINE, 3);
        ui.key[ui.nkeys] = o;
        ui.key_text[ui.nkeys] = in(o, &gp_text_15, C_TEXT, text[0] == ' ' ? "_" : text);
        col += span;
    }
    rect(p, 0, 216, GP_UI_W, 1, C_LINE);
    at(p, 8, 222, &gp_label_11, C_OFF, T(MSG_GP150_E1_CURSOR));
    at(p, 112, 222, &gp_label_11, C_OFF, T(MSG_GP150_E2_ROW));
    at(p, 228, 222, &gp_label_11, C_OFF, T(MSG_GP150_KEY_OK));
}

/* ---- showing the state ----------------------------------------------------------------------------------- */

static const char *const divisions[] = { "1/1", "1/2", "1/2D", "1/2T", "1/4", "1/4D", "1/4T", "1/8", "1/8D", "1/8T",
                                         "1/16" };

/* a division of the tempo when synced, ON / OFF for a switch, one decimal when the steps are smaller than one */
static void value_text(char *to, size_t n, const struct gp_param *p)
{
    if (p->synced) {
        lv_snprintf(to, n, "%s", divisions[LV_CLAMP(0, (int)(p->value + 0.5f), 10)]);
        return;
    }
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
        width = (int)((float)c->bar * (p.value - p.min) / (p.max - p.min) + 0.5f);
    }
    set_text(c->label, name);
    set_text(c->tag, used ? tag : "");
    set_text(c->value, value);
    set_color(c->label, active ? C_LABEL : C_OFF);
    set_color(c->value, active ? C_TEXT : C_LABEL);
    show(c->track, used);
    show(c->fill, used);
    set_width(c->fill, LV_CLAMP(0, width, c->bar));
    set_bg(c->fill, active ? C_ACC : C_OFF);
}

/* the radio: off, asked, on, connected */
static void bt_show(lv_obj_t *image)
{
    static const uint32_t color[4] = { C_OFF, C_LABEL, C_ACC, C_TUNED };
    lv_obj_set_style_image_recolor(image, rgb(color[gp_status.bt & 3]), 0);
}

/* "01A": the preset and its scene */
static void number_text(char *to, int preset, int scene)
{
    lv_snprintf(to, 8, "%02d%c", preset + 1, 'A' + scene);
}

static void volume_text(char *to, size_t n);
static void battery_text(char *to, size_t n);

static void home_show(void)
{
    char text[96] = "";
    int sel = gp_state.sel;
    lv_snprintf(text, sizeof text, "VOL %u", (unsigned)((gp_status.volume * 100 + 127) / 255));
    set_text(ui.volume, text);
    lv_snprintf(text, sizeof text, "%d BPM", (int)gp_state.bpm);
    set_text(ui.bpm, text);
    number_text(text, gp_state.preset, gp_state.scene);
    set_text(ui.top_no, text);
    set_text(ui.hero_no, text);
    set_text(ui.hero_name, gp_app_preset_name());
    lv_obj_update_layout(ui.hero_no);
    int after = LV_MAX(108, 8 + lv_obj_get_width(ui.hero_no) + 8);      /* a number above 99 is wider */
    lv_obj_set_x(ui.hero_name, after);
    lv_obj_set_x(ui.top_name, gp_state.preset >= 99 ? 108 : 100);
    lv_snprintf(text, sizeof text, "%d%%", gp_app_cost());
    set_text(ui.home_dsp, text);
    set_color(ui.home_dsp, gp_state.full || gp_app_cost() > 90 ? C_CLIP : C_TEXT);
    for (int k = 0; k < GP_SCENES; k++)
        set_bg(ui.scene_bar[k], k == gp_state.scene ? C_ACC : C_TRACK);
    lv_snprintf(text, sizeof text, "%s%s", gp_app_preset_name(), gp_state.changed ? " *" : "");
    set_text(ui.top_name, text);
    bt_show(ui.home_bt);
    gp_battery_step((int)gp_status.battery_mv, (int)gp_status.charging, lv_tick_get());
    battery_show();
    grid_show(&ui.home_chain);
    int used = 0;                       /* the effects that are on, in the order of the chain */
    text[0] = 0;
    for (int k = 0; k < gp_app_blocks(); k++) {
        int b = gp_app_block(k);
        if (gp_state.on[b] && used < (int)sizeof text - 1)
            used += lv_snprintf(text + used, sizeof text - (size_t)used, "%s%s", used ? " · " : "", gp_fx_name(b));
    }
    set_text(ui.sub, used ? text : T(MSG_GP150_NO_EFFECT));
    lv_snprintf(text, sizeof text, "%u ms", (unsigned)gp_status.redraw_ms);
    set_text(ui.bench, text);
    set_text(ui.warning, gp_status.crash ? gp_status.crash : !gp_status.audio_running ? T(MSG_GP150_AUDIO_STOPPED)
             : gp_state.full ? T(MSG_GP150_NO_DSP) : "");
    lv_obj_set_y(ui.warning, gp_state.stomp != FEET_PRESETS ? KNOBS_Y - 13 : 168);
    lv_image_set_src(ui.mode_icon, gp_state.stomp == FEET_STOMP ? &icon_mode_stomp
                     : gp_state.stomp == FEET_SCENES ? &icon_mode_scene : &icon_mode_preset);
    uint32_t mode = gp_state.stomp == FEET_STOMP ? C_STOMP : gp_state.stomp == FEET_SCENES ? C_SCENES : C_WHITE;
    lv_obj_set_style_image_recolor(ui.mode_icon, rgb(mode), 0);
    set_border(ui.mode_box, gp_state.stomp == FEET_PRESETS ? C_BORDER_OFF : mode);
    set_bg(ui.mode_line, gp_state.stomp == FEET_PRESETS ? C_LINE : mode);
    show(ui.hero, gp_state.stomp == FEET_PRESETS);
    show(ui.stomp, gp_state.stomp == FEET_STOMP);
    show(ui.scenes, gp_state.stomp == FEET_SCENES);
    if (gp_state.stomp == FEET_STOMP)
        stomp_show();
    else if (gp_state.stomp == FEET_SCENES)
        scenes_show();
    char tag[TAG_LEN];
    for (int k = 0; k < 3; k++)
        cell_show(&ui.knob[k], sel, k, gp_fx_menu(sel) < 0 ? "" : tag_of(tag, sel), 1);
}

static void on_show(lv_obj_t *button, lv_obj_t *text, int block)
{
    int on = gp_state.on[block];
    uint32_t color = color_of(block);
    set_border(button, color);
    set_bg(button, color);
    set_opa(button, on ? LV_OPA_COVER : LV_OPA_TRANSP);
    set_text(text, on ? "ON" : "OFF");
    set_color(text, on ? C_BG : color);
}

/* the place the edit screen is about: of the picked block, under the highlight, or of the selected block */
static int edit_place(void)
{
    if (gp_state.moving)
        return gp_state.at;
    return gp_state.focus < EDIT_PLACE + GP_PLACES ? gp_state.focus - EDIT_PLACE : gp_app_place(gp_state.sel);
}

static void edit_show(void)
{
    char text[96];              /* the hint: two lines */
    int place = edit_place(), block = gp_app_shown(), page = gp_app_row(), pages = gp_app_rows();
    int32_t view[GP_PLACES];
    gp_app_view(view);
    int c = view[place], values = !gp_state.moving && c >= 0 && gp_fx_models(c);

    number_text(text, gp_state.preset, gp_state.scene);
    set_text(ui.no, text);
    lv_snprintf(text, sizeof text, "%s%s", gp_app_preset_name(), gp_state.changed ? " *" : "");
    set_text(ui.name, text);
    lv_obj_set_x(ui.name, gp_state.preset >= 99 ? 108 : 100);
    volume_text(text, sizeof text);
    set_text(ui.top_volume, text);
    lv_snprintf(text, sizeof text, "%c", 'A' + (int)gp_state.scene);
    set_text(ui.scene, text);
    lv_snprintf(text, sizeof text, "DSP %d%%", gp_app_cost());
    set_text(ui.top_dsp, text);
    set_color(ui.top_dsp, gp_state.full || gp_app_cost() > 90 ? C_CLIP : C_LABEL);
    bt_show(ui.edit_bt);
    chips_show(&ui.edit_chain, 1);

    set_bg(ui.divider, c >= 0 ? color_of(c) : C_LINE);
    show(ui.on, values);
    if (values)
        on_show(ui.on, ui.on_text, block);
    char tag[TAG_LEN];
    set_text(ui.tag, c >= 0 ? tag_of(tag, c) : "");
    set_color(ui.tag, c >= 0 ? color_of(c) : C_DIM);
    lv_obj_update_layout(ui.tag);
    int x = 63 + (c >= 0 ? lv_obj_get_width(ui.tag) + 6 : 0);
    const char *name = values ? gp_fx_name(block) : c < 0 ? T(MSG_GP150_EMPTY_SLOT) : gp_fx_name(c);
    lv_point_t size;
    lv_text_get_size(&size, name, &gp_text_15, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    int width = LV_MIN(size.x, 196 - x);
    lv_obj_set_pos(ui.model, x, BAR_Y + 3);
    lv_obj_set_size(ui.model, width + 1, 18);
    set_text(ui.model, name);
    lv_obj_set_x(ui.arrow, x + width + 7);
    show(ui.arrow, values);
    if (gp_state.full)
        lv_snprintf(text, sizeof text, "%s", T(gp_state.full == GP_NO_MEMORY ? MSG_GP150_NO_MEMORY : MSG_GP150_NO_DSP));
    else
        lv_snprintf(text, sizeof text, T(MSG_GP150_SERIES), place + 1);
    set_text(ui.place, text);
    set_color(ui.place, gp_state.full ? C_CLIP : C_OFF);

    if (gp_app_can_delete() || gp_state.moving)
        lv_snprintf(text, sizeof text, "%s\n%s", T(MSG_GP150_HINT_TURN),
                    T(gp_app_can_delete() ? MSG_GP150_HINT_DELETE : MSG_GP150_HINT_CANCEL));
    else
        lv_snprintf(text, sizeof text, "%s", values ? "" : c < 0 ? T(MSG_GP150_HINT_ADD) : T(MSG_GP150_HINT_HOLD));
    set_text(ui.hint, text);
    show(ui.values, values);
    for (int k = 0; k < 3; k++)
        cell_show(&ui.param[k], block, 3 * page + k, "", 1);
    lv_obj_set_style_opa(ui.prev, page > 0 ? LV_OPA_COVER : LV_OPA_20, 0);      /* dim: no page that way */
    lv_obj_set_style_opa(ui.next, page < pages - 1 ? LV_OPA_COVER : LV_OPA_20, 0);
}

static void preset_text(char *no, char *name, int n)
{
    lv_snprintf(no, 8, "%02d", n + 1);
    gp_presets_name(n, name);
}

/* two banks at a time */
static void presets_show(void)
{
    char no[8], name[PRESET_NAME_LEN + 1], text[40];
    int pick = gp_state.pick, first = pick / LIST_PRESETS * LIST_PRESETS;
    lv_snprintf(text, sizeof text, T(MSG_GP150_PRESETS_COUNT), pick + 1, GP_PRESETS);
    set_text(ui.presets_title, text);
    for (int i = 0; i < LIST_PRESETS; i++) {
        int n = first + i, sel = n == pick;
        preset_text(no, name, n);
        set_text(ui.entry[i].no, no);
        set_text(ui.entry[i].text, name);
        set_bg(ui.entry[i].box, sel ? C_TRACK : C_BG);
        set_border(ui.entry[i].box, sel ? C_ACC : n == gp_state.preset ? C_BORDER_OFF : C_BG);
        set_color(ui.entry[i].text, sel ? C_TEXT : C_LABEL);
    }
}

static void save_show(void)
{
    char no[8], name[PRESET_NAME_LEN + 1];
    preset_text(no, name, gp_state.pick);
    set_text(ui.dest_no, no);
    set_text(ui.dest_name, name);
    set_text(ui.name_text, gp_state.name);
    set_text(ui.save_title, gp_state.save_failed ? T(MSG_GP150_SAVE_FAILED) : T(MSG_GP150_SAVE_PRESET));
    set_color(ui.save_title, gp_state.save_failed ? C_CLIP : C_LABEL);
}

static void name_show(void)
{
    char text[GP_NAME_MAX + 1];
    int i = 0;
    for (; i < GP_NAME_MAX && gp_state.name[i]; i++)
        text[i] = gp_state.name[i];
    text[i] = 0;
    set_text(ui.typed, text);
    lv_snprintf(text, sizeof text, "%d/%d", i, GP_NAME_MAX);
    set_text(ui.count, text);
    lv_point_t size;
    char left[GP_NAME_MAX + 1];
    lv_strlcpy(left, gp_state.name, (size_t)gp_state.caret + 1);
    lv_text_get_size(&size, left, &gp_value_25, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_EXPAND);
    lv_obj_set_x(ui.caret, 18 + size.x);
}

static lv_area_t focus_area(void)
{
    int f = gp_state.focus;
#define AREA(x, y, w, h) ((lv_area_t){ (x), (y), (w), (h) })     /* here: x, y, width, height */
    if (gp_state.screen == GP_HOME) {
        if (f == HOME_MENU)
            return AREA(1, 1, 30, 29);
        if (f == HOME_MODE)
            return AREA(30, 1, 30, 29);
        if (f >= HOME_SCENE_A)
            return AREA(2 + (f - HOME_SCENE_A) * 79, 119, 79, 62);
        if (f >= HOME_FOOT_A)
            return AREA(2 + (f - HOME_FOOT_A) * 159, 119, 157, 62);
        return AREA(59, 1, 156, 29);
    }
    if (gp_state.screen == GP_LIST)
        return AREA(2, LIST_Y - 1 + gp_state.pick % LIST_PRESETS * 22, 316, 23);
    if (gp_state.screen == GP_SAVE)
        return f == SAVE_DEST ? AREA(6, 56, 308, 44) : f == SAVE_NAME ? AREA(6, 126, 308, 44) : AREA(193, 177, 122, 36);
    if (gp_state.screen == GP_NAME && f < ui.nkeys)
        return AREA(lv_obj_get_x(ui.key[f]) - 1, lv_obj_get_y(ui.key[f]) - 1, lv_obj_get_width(ui.key[f]) + 2,
                    KEY_H);
    if (gp_state.screen == GP_MODELS) {
        int b = gp_state.sel, n = gp_fx_models(b), start = gp_state.cursor, end = gp_state.cursor + 1;
        while (start > 0 && !lv_strcmp(gp_fx_model_type(b, start - 1), gp_fx_model_type(b, start)))
            start--;
        while (end < n && !lv_strcmp(gp_fx_model_type(b, end), gp_fx_model_type(b, start)))
            end++;
        int row = gp_state.cursor - start - first_line(gp_state.cursor - start, end - start);
        return AREA(column[2].x - 1, LIST_Y + row * LIST_H - 1, column[2].w + 2, LIST_H + 1);
    }
    if (gp_state.screen >= GP_MENU)
        return more_focus(gp_state.screen, f);
    if (gp_state.moving || f < EDIT_PLACE + GP_PLACES)
        return chain_area(gp_state.moving ? gp_state.at : f - EDIT_PLACE);
    switch (f) {
    case EDIT_ON:    return AREA(3, BAR_Y - 2, 52, 28);
    case EDIT_MODEL: return AREA(59, BAR_Y - 1, lv_obj_get_x(ui.arrow) - 59 + 10, 26);
    case EDIT_PREV:  return AREA(2, PARAM_Y + 22, 16, 40);
    case EDIT_NEXT:  return AREA(GP_UI_W - 18, PARAM_Y + 22, 16, 40);
    case EDIT_FULL:  return AREA(271, BAR_Y - 2, 46, 28);
    case EDIT_MENU:  return AREA(1, 1, 30, 28);
    case EDIT_HOME:  return AREA(30, 1, 30, 28);
    case EDIT_NAME:  return AREA(59, 1, 197, 28);
    default:         return AREA(255, 1, 33, 28);      /* EDIT_SCENE */
    }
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

/* one line of a column; sel: the one in use there; dim: not enough DSP */
static void line_show(int c, int i, const char *text, int used, int sel, uint32_t color, int dim)
{
    lv_obj_t *o = ui.line[c][i].box;
    show(o, used);
    if (!used)
        return;
    set_text(ui.line[c][i].text, text);
    set_bg(o, sel ? C_TRACK : C_BG);
    set_border(o, sel ? color : C_BG);
    set_color(ui.line[c][i].text, sel ? C_TEXT : dim ? C_DIM : C_LABEL);
}

static void models_show(void)
{
    char text[64];
    int b = gp_state.sel, n = gp_fx_models(b), cursor = gp_state.cursor, fits = gp_app_fits(b, cursor);
    uint32_t color = color_of(b);

    char tag[TAG_LEN];
    lv_snprintf(text, sizeof text, T(MSG_GP150_SELECT_EFFECT), tag_of(tag, b), cursor + 1, n);
    set_text(ui.list_title, text);
    lv_snprintf(text, sizeof text, fits ? T(MSG_GP150_DSP_OF) : T(MSG_GP150_DSP_OVER), gp_app_cost());
    set_text(ui.list_cost, text);
    set_color(ui.list_cost, fits ? C_OFF : C_CLIP);

    /* the first column: the blocks of the chain; for a new one, the menus it can be of */
    int list[GP_MENUS > GP_BLOCKS ? GP_MENUS : GP_BLOCKS], rows = 0, at_row = 0;
    if (gp_state.adding) {
        for (int m = 0; m < GP_MENUS; m++)
            if (m != GP_MENU_NS) {
                if (m == gp_fx_menu(b))
                    at_row = rows;
                list[rows++] = m;
            }
    } else {
        for (int k = 0; k < gp_app_blocks(); k++) {
            if (gp_app_block(k) == b)
                at_row = rows;
            list[rows++] = gp_app_block(k);
        }
    }
    for (int i = 0, k = first_line(at_row, rows); i < LIST_ROWS; i++, k++) {
        int used = k < rows, id = used ? list[k] : -1;
        int menu = !used ? -1 : gp_state.adding ? id : gp_fx_menu(id);
        char name[24] = "";
        if (used) {
            int ordinal = gp_state.adding ? 0 : gp_app_ordinal(id);
            if (ordinal)
                lv_snprintf(name, sizeof name, "%s %d", cat[menu].name, ordinal);
            else
                lv_snprintf(name, sizeof name, "%s", cat[menu].name);
        }
        line_show(0, i, name, used, k == at_row, color, 0);
        if (used && ui.line[0][i].block != menu) {
            ui.line[0][i].block = menu;
            lv_image_set_src(ui.line[0][i].icon, icons_20[cat[menu].icon]);
            lv_obj_set_style_image_recolor(ui.line[0][i].icon, rgb(cat[menu].color), 0);
        }
    }

    /* the types: runs of models of the same one */
    int types = 0, at_type = 0, start = 0, end = n;
    for (int i = 0; i < n; i++) {
        if (!i || lv_strcmp(gp_fx_model_type(b, i), gp_fx_model_type(b, i - 1))) {
            if (i <= cursor) {
                at_type = types;
                start = i;
            } else if (end == n) {
                end = i;
            }
            types++;
        }
    }
    int first = first_line(at_type, types), t = -1, row = 0;
    for (int i = 0; i < n && row < LIST_ROWS; i++)
        if (!i || lv_strcmp(gp_fx_model_type(b, i), gp_fx_model_type(b, i - 1))) {
            if (++t >= first) {
                line_show(1, row, gp_fx_model_type(b, i), 1, t == at_type, color, 0);
                row++;
            }
        }
    while (row < LIST_ROWS)
        line_show(1, row++, "", 0, 0, color, 0);

    for (int i = 0, m = start + first_line(cursor - start, end - start); i < LIST_ROWS; i++, m++) {
        if (m < end)
            lv_snprintf(text, sizeof text, "%02d. %s", m - start + 1, gp_fx_model_name(b, m));
        line_show(2, i, m < end ? text : "", m < end, m == cursor, color, m < end && !gp_app_fits(b, m));
    }
}

void gp_ui_show(void)
{
    if (built_lang != i18n_lang) {
        lv_obj_clean(lv_screen_active());
        memset(&ui, 0, sizeof ui);
        gp_ui_create();
    }
    int screen = gp_state.screen;
    /* the meters lie over every screen: those with something of their own there hide them */
    int metered = screen != GP_MIDI && screen != GP_LINK && screen != GP_EQ_SCREEN &&
                  screen != GP_LOOPER;
    for (int m = 0; m < 2; m++)
        for (int i = 0; i < METERS; i++)
            show(ui.meter[m][i], metered);
    show(ui.dsp, metered);
    show(ui.dsp_track, metered);
    show(ui.home, screen == GP_HOME);
    show(ui.edit, screen == GP_EDIT);
    show(ui.models, screen == GP_MODELS);
    show(ui.presets, screen == GP_LIST);
    show(ui.save, screen == GP_SAVE);
    show(ui.naming, screen == GP_NAME);
    if (screen == GP_HOME)
        home_show();
    else if (screen == GP_EDIT)
        edit_show();
    else if (screen == GP_MODELS)
        models_show();
    else if (screen == GP_LIST)
        presets_show();
    else if (screen == GP_SAVE)
        save_show();
    else if (screen == GP_NAME)
        name_show();
    more_show(screen);
    meters_show();

    lv_obj_update_layout(ui.edit);      /* the model's frame follows its arrow */
    lv_obj_update_layout(ui.naming);
    lv_area_t a = focus_area();
    if (a.x1 != focus_shown.x1 || a.y1 != focus_shown.y1 || a.x2 != focus_shown.x2 || a.y2 != focus_shown.y2) {
        focus_shown = a;
        lv_obj_set_pos(ui.focus, a.x1, a.y1);
        lv_obj_set_size(ui.focus, a.x2, a.y2);
        lv_obj_set_pos(ui.hold, a.x1, a.y1 + a.y2 + 2);
    }
    show(ui.focus, screen != GP_TUNER);
    set_width(ui.hold, a.x2 * gp_state.hold / 100);
}

/* ---- stomp mode, the menu and its screens ---------------------------------------------------------------- */

static void stomp_show(void)
{
    char text[40];
    for (int f = 0; f < 2; f++) {
        int b = gp_app_stomp_block(f, 0), on = gp_app_stomp_on(f);
        int several = b >= 0 && gp_app_stomp_block(f, 1) >= 0;     /* their tags; one block: its name */
        uint32_t color = b < 0 ? C_DIM : color_of(b);
        char tag[TAG_LEN];
        set_border(ui.foot[f].box, on ? color : C_BORDER_OFF);
        set_bg(ui.foot[f].box, on ? C_TRACK : C_BG);
        set_color(ui.foot[f].key, on ? C_TEXT : C_OFF);
        set_text(ui.foot[f].tag, b < 0 || several ? "" : tag_of(tag, b));
        for (int k = 0; k < GP_FOOT_MAX; k++) {
            int m = several ? gp_app_stomp_block(f, k) : -1;
            set_text(ui.foot[f].member[k], m < 0 ? "" : tag_of(tag, m));
            set_color(ui.foot[f].member[k], m >= 0 && gp_state.on[m] ? color_of(m) : C_OFF);
        }
        set_color(ui.foot[f].tag, on ? color : C_OFF);
        if (b < 0)
            lv_snprintf(text, sizeof text, "TAP · %d BPM", (int)gp_state.bpm);
        else
            lv_snprintf(text, sizeof text, "%s", several ? "" : gp_fx_name(b));
        set_text(ui.foot[f].name, text);
        set_color(ui.foot[f].name, on ? C_TEXT : C_LABEL);
        set_bg(ui.foot[f].bar, on ? color : C_LINE);
        set_text(ui.foot[f].state, b < 0 ? "" : on ? "ON" : "OFF");
        set_color(ui.foot[f].state, on ? color : C_OFF);
    }
}

static void scenes_show(void)
{
    for (int n = 0; n < GP_SCENES; n++) {
        int playing = n == gp_state.scene, blocks = gp_app_scene_blocks(n), used = 0;
        set_border(ui.card[n].box, playing ? C_SCENES : C_BORDER_OFF);
        set_bg(ui.card[n].box, playing ? C_TRACK : C_BG);
        set_color(ui.card[n].key, playing ? C_SCENES : C_OFF);
        for (int k = 0; k < gp_app_blocks(); k++) {
            int b = gp_app_block(k);
            if (blocks >> b & 1)
                set_bg(ui.card[n].mark[used++], color_of(b));
        }
        for (int i = 0; i < GP_PLACES; i++)
            show(ui.card[n].mark[i], i < used);
    }
}

static const struct { int x, y; } tile_at[MENU_ITEMS] = { { 4, 40 }, { 110, 40 }, { 216, 40 }, { 4, 138 }, { 110, 138 }, { 216, 138 } };

static void menu_create(lv_obj_t *p)
{
    static const uint16_t names[MENU_ITEMS] = { MSG_GP150_CHAIN, MSG_SHARED_FN_TUNER, MSG_GP150_PRESETS, MSG_GP150_CONTROLS, MSG_GP150_GLOBAL, 0 };
    static const lv_image_dsc_t *const images[MENU_ITEMS] = {
        &icon_m_chain, &icon_g_tuner, &icon_g_presets, &icon_g_controls, &icon_m_global, &icon_g_io };
    at(p, 8, 8, &gp_label_11, C_LABEL, T(MSG_GP150_MENU));
    for (int i = 0; i < MENU_ITEMS; i++) {
        lv_obj_t *o = frame(p, tile_at[i].x, tile_at[i].y, 100, 94, C_BORDER_OFF, 4);
        ui.tile[i] = o;
        ui.tile_icon[i] = icon(o, images[i], C_LABEL);
        lv_obj_align(ui.tile_icon[i], LV_ALIGN_CENTER, 0, -14);
        ui.tile_text[i] = label(o, &gp_bold_13, C_TEXT, i == MENU_MIDI ? "MIDI" : T(names[i]));
        lv_obj_align(ui.tile_text[i], LV_ALIGN_CENTER, 0, 24);
    }
}

static void full_create(lv_obj_t *p)
{
    ui.full_title = at(p, 8, 7, &gp_text_15, C_TEXT, "");
    lv_label_set_long_mode(ui.full_title, LV_LABEL_LONG_DOT);
    lv_obj_set_size(ui.full_title, 240, 18);
    ui.full_on = frame(p, 266, 3, 48, 24, C_TEXT, 3);
    ui.full_on_text = in(ui.full_on, &gp_bold_13, C_BG, "");
    for (int r = 0; r < FULL_ROWS; r++) {
        lv_obj_t *o = box(p, 0, FULL_Y + r * FULL_H, GP_UI_W, FULL_H);
        ui.full_row[r] = o;
        rect(o, 0, FULL_H - 1, GP_UI_W, 1, C_LINE);
        ui.full_mark[r] = rect(o, 3, 5, 3, FULL_H - 11, C_ACC);
        for (int k = 0; k < 3; k++) {
            struct cell *c = &ui.full_cell[3 * r + k];
            int x = 12 + k * 102;
            c->label = at(o, x, 3, &gp_label_11, C_LABEL, "");
            lv_label_set_long_mode(c->label, LV_LABEL_LONG_CLIP);
            lv_obj_set_size(c->label, 92, 14);
            c->tag = at(o, x, 3, &gp_label_11, C_OFF, "");
            c->value = at(o, x, 16, &gp_value_20, C_TEXT, "");
            c->bar = 90;
            c->track = rect(o, x, FULL_H - 9, c->bar, 3, C_TRACK);
            c->fill = rect(o, x, FULL_H - 9, 1, 3, C_ACC);
        }
    }
}

static void controls_create(lv_obj_t *p)
{
    at(p, 8, 8, &gp_label_11, C_LABEL, T(MSG_GP150_CONTROLS_TITLE));
    for (int i = 0; i < GP_PLACES; i++) {
        lv_obj_t *o = frame(p, 3 + (i % 2) * 159, 40 + (i / 2) * 29, 155, 27, C_BORDER_OFF, 3);
        ui.member[i].box = o;
        ui.member[i].tag = at(o, 6, 6, &gp_label_11, C_LABEL, "");
        ui.member[i].name = at(o, 34, 4, &gp_body_13, C_TEXT, "");
        lv_label_set_long_mode(ui.member[i].name, LV_LABEL_LONG_DOT);
        lv_obj_set_size(ui.member[i].name, 76, 16);
        for (int f = 0; f < 2; f++) {
            lv_obj_t *m = frame(o, 114 + f * 19, 4, 17, 17, C_BORDER_OFF, 3);
            lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
            ui.member[i].foot[f] = m;
            in(m, &gp_label_11, C_OFF, f ? "B" : "A");
        }
    }
    rect(p, 0, 216, GP_UI_W, 1, C_LINE);
    ui.controls_note = at(p, 8, 222, &gp_label_11, C_OFF, "");
    at(p, 228, 222, &gp_label_11, C_OFF, T(MSG_GP150_KEY_STORE));
}

#define CENT_X(c) (160 + (c) * 3)     /* -50..50 cents across 300 px */

static void tuner_create(lv_obj_t *p)
{
    at(p, 8, 8, &gp_label_11, C_LABEL, T(MSG_SHARED_FN_TUNER));
    ui.note = at(p, 0, 48, &gp_hero_58, C_TEXT, "");
    lv_obj_set_width(ui.note, GP_UI_W);
    lv_obj_set_style_text_align(ui.note, LV_TEXT_ALIGN_CENTER, 0);
    ui.sharp = at(p, 182, 54, &gp_title_27, C_TEXT, "#");
    ui.octave = at(p, 182, 86, &gp_value_20, C_OFF, "");
    for (int c = -50; c <= 50; c += 5) {
        int big = c % 25 == 0;
        rect(p, CENT_X(c), big ? 132 : 140, 1, big ? 28 : 16, big ? C_OFF : C_BORDER_OFF);
    }
    ui.needle = rect(p, CENT_X(0) - 2, 126, 5, 40, C_TUNED);
    ui.hz = at(p, 10, 190, &gp_value_20, C_LABEL, "");
    ui.cents = at_right(p, 310, 190, &gp_value_20, C_LABEL, "");
    ui.reference = at(p, 0, 196, &gp_label_11, C_OFF, "");
    lv_obj_set_width(ui.reference, GP_UI_W);
    lv_obj_set_style_text_align(ui.reference, LV_TEXT_ALIGN_CENTER, 0);
    rect(p, 0, 216, GP_UI_W, 1, C_LINE);
    at(p, 8, 222, &gp_label_11, C_OFF, "E1 · A4");
    at(p, 228, 222, &gp_label_11, C_OFF, T(MSG_GP150_KEY_EXIT));
}

/* the items in two columns, the values of the highlighted one below */
#define ITEM_X(i) (4 + ((i) % 2) * 158)
#define ITEM_PITCH (160 / ((GLOBAL_ITEMS + 1) / 2))     /* the rows share the space above the values */
#define ITEM_Y(i) (27 + ((i) / 2) * ITEM_PITCH)
#define ITEM_W    154
#define ITEM_H    (ITEM_PITCH - 3)
#define SET_Y     189
#define SET_H     46

static void global_create(lv_obj_t *p)
{
    static const uint16_t names[GLOBAL_ITEMS] = { MSG_GP150_OUTPUT, MSG_GP150_TEMPO, MSG_GP150_DISPLAY, MSG_GP150_FOOTSWITCHES, MSG_SHARED_FN_TUNER,
        MSG_GP150_BLUETOOTH, MSG_GP150_ABOUT, MSG_GP150_RESET, MSG_GP150_UPDATE, MSG_GP150_EQ, MSG_GP150_LOOPER, MSG_GP150_USB_AUDIO };
    static const lv_image_dsc_t *const images[GLOBAL_ITEMS] = {
        &icon_g_io, &icon_g_latency, &icon_g_display, &icon_g_fs, &icon_g_tuner, &icon_g_bt, &icon_g_system, &icon_g_reset, &icon_g_update, &icon_g_io, &icon_g_io, &icon_g_io };
    lv_obj_set_style_bg_color(p, rgb(C_BG), 0);         /* over the meters of the screens below */
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    at(p, 8, 8, &gp_label_11, C_LABEL, T(MSG_GP150_GLOBAL));
    for (int i = 0; i < GLOBAL_ITEMS; i++) {
        lv_obj_t *o = frame(p, ITEM_X(i), ITEM_Y(i), ITEM_W, ITEM_H, C_BORDER_OFF, 4);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        ui.item[i] = o;
        ui.item_icon[i] = icon(o, images[i], C_LABEL);
        lv_obj_align(ui.item_icon[i], LV_ALIGN_LEFT_MID, 8, 0);
        ui.item_text[i] = label(o, &gp_bold_13, C_TEXT, T(names[i]));
        lv_obj_align(ui.item_text[i], LV_ALIGN_LEFT_MID, 38, 0);
    }
    rect(p, 0, SET_Y - 3, GP_UI_W, 1, C_LINE);
    for (int k = 0; k < 3; k++) {
        lv_obj_t *o = frame(p, 4 + k * 106, SET_Y, 100, SET_H, C_BORDER_OFF, 4);
        ui.set_box[k] = o;
        ui.set_name[k] = label(o, &gp_label_11, C_LABEL, "");
        lv_obj_align(ui.set_name[k], LV_ALIGN_TOP_MID, 0, 3);
        ui.set_value[k] = label(o, &gp_value_20, C_TEXT, "");
        lv_obj_align(ui.set_value[k], LV_ALIGN_TOP_MID, 0, 16);
    }
    ui.set_note = at(p, 0, SET_Y + 6, &gp_bold_13, C_TEXT, "");
    ui.set_more = at(p, 0, SET_Y + 24, &gp_label_11, C_OFF, "");
    lv_obj_set_width(ui.set_note, GP_UI_W);
    lv_obj_set_width(ui.set_more, GP_UI_W);
    lv_obj_set_style_text_align(ui.set_note, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_align(ui.set_more, LV_TEXT_ALIGN_CENTER, 0);
}

static lv_obj_t *screen_box(lv_obj_t *s)
{
    return box(s, 0, 0, GP_UI_W, GP_UI_H);
}

/* ---- MIDI: the links and the editor of one --------------------------------------------------------------- */

#define MIDI_Y 32
#define MIDI_H 26
#define FIELD_Y 32
#define FIELD_H 22

static void midi_create(lv_obj_t *p)
{
    lv_obj_set_style_bg_color(p, rgb(C_BG), 0);         /* over the meters of the screens below */
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    at(p, 8, 8, &gp_label_11, C_LABEL, T(MSG_GP150_MIDI_TITLE));
    for (int i = 0; i < GP_LINK_SHOWN; i++) {
        lv_obj_t *o = frame(p, 3, MIDI_Y + i * MIDI_H, 314, MIDI_H - 2, C_BORDER_OFF, 3);
        ui.midi_line[i].box = o;
        ui.midi_line[i].cc = at(o, 6, 4, &gp_bold_13, C_ACC, "");
        ui.midi_line[i].text = at(o, 62, 4, &gp_body_13, C_TEXT, "");
        lv_label_set_long_mode(ui.midi_line[i].text, LV_LABEL_LONG_DOT);
        lv_obj_set_size(ui.midi_line[i].text, 228, 16);
        ui.midi_line[i].scope = at(o, 298, 5, &gp_label_11, C_LABEL, "");
    }
    rect(p, 0, 216, GP_UI_W, 1, C_LINE);
    ui.midi_note = at(p, 8, 222, &gp_label_11, C_OFF, "");
}

static void linked_create(lv_obj_t *p)
{
    lv_obj_set_style_bg_color(p, rgb(C_BG), 0);         /* over the meters of the screens below */
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    at(p, 8, 8, &gp_label_11, C_LABEL, T(MSG_GP150_LINK_TITLE));
    for (int i = 0; i < LINK_FIELDS; i++) {
        lv_obj_t *o = frame(p, 3, FIELD_Y + i * FIELD_H, 314, FIELD_H - 1, C_BORDER_OFF, 3);
        ui.field[i].box = o;
        ui.field[i].name = at(o, 6, 4, &gp_label_11, C_LABEL, "");
        ui.field[i].value = at(o, 112, 2, &gp_body_13, C_TEXT, "");
        lv_label_set_long_mode(ui.field[i].value, LV_LABEL_LONG_DOT);
        lv_obj_set_size(ui.field[i].value, 196, 16);
    }
}

static const char *fn_name(int fn)
{
    return fn == FSF_PRESET_DOWN ? T(MSG_GP150_PRESET_DOWN) : fn == FSF_PRESET_UP ? T(MSG_GP150_PRESET_UP) :
           fn == FSF_TAP ? T(MSG_GP150_TAP_TEMPO) : fn == FSF_TUNER ? T(MSG_SHARED_FN_TUNER) :
           fn == FSF_MODE ? T(MSG_GP150_PRESET_STOMP) : "-";
}

static const char *act_name(int act)
{
    static const uint16_t names[ACT_COUNT] = { MSG_GP150_ACT_BLOCK, MSG_GP150_ACT_BLOCK_INV, MSG_GP150_ACT_PARAM,
                                               MSG_GP150_ACT_FN, MSG_GP150_ACT_SCENE, MSG_GP150_ACT_NONE };
    return T(names[act]);
}

/* what the link acts on, "-" = a block that is not in the chain */
static void target_text(char *to, size_t n, const struct control *l)
{
    char tag[TAG_LEN];
    if (l->action == CA_FN) {
        lv_snprintf(to, n, "%s", fn_name(l->arg));
    } else if (l->action == CA_SCENE) {
        if (l->arg == SCENE_NEXT || l->arg == SCENE_PREV)
            lv_snprintf(to, n, "%s", l->arg == SCENE_NEXT ? T(MSG_GP150_SCENE_NEXT) : T(MSG_GP150_SCENE_PREV));
        else
            lv_snprintf(to, n, "%c", 'A' + l->arg % GP_SCENES);
    } else if (l->slot >= 0 && l->slot < GP_BLOCKS && gp_app_place(l->slot) >= 0) {
        lv_snprintf(to, n, "%s · %s", tag_of(tag, l->slot), gp_fx_name(l->slot));
    } else {
        lv_snprintf(to, n, "-");
    }
}

/* the parameter's name, and a value of it as the link holds it */
static void param_text(char *name, size_t n, char *value, size_t nv, const struct control *l, float v)
{
    int k = gp_midi_param(l);
    lv_snprintf(name, n, "-");
    lv_snprintf(value, nv, "-");
    if (k < 0)
        return;
    struct gp_param p;
    gp_fx_param(l->slot, k, &p);
    lv_snprintf(name, n, "%s", p.name);
    p.value = v;
    value_text(value, nv, &p);
}

static void source_text(char *to, size_t n, int key)
{
    int src = gp_midi_source(key);
    if (src < SRC_EXP)
        lv_snprintf(to, n, "CC %d", src);
    else
        lv_snprintf(to, n, "%s", src == SRC_EXP ? "EXP" : src == SRC_FS1 ? "FS1" : "FS2");
}

static void link_text(char *to, size_t n, const struct control *l)
{
    char target[48], name[24], value[12], tag[TAG_LEN];
    if (l->action == CA_NOTHING) {
        lv_snprintf(to, n, "%s", T(MSG_GP150_ACT_NONE));
    } else if (l->action == CA_PARAM && gp_midi_param(l) >= 0) {
        param_text(name, sizeof name, value, sizeof value, l, l->off);
        lv_snprintf(to, n, "%s · %s", tag_of(tag, l->slot), name);
    } else {
        target_text(target, sizeof target, l);
        lv_snprintf(to, n, "%s%s", l->action == CA_SCENE ? "> " : "", target);
    }
}

static void midi_show(void)
{
    int n = gp_midi_items(), first = gp_state.focus - (GP_LINK_SHOWN - 1);
    first = first < 0 ? 0 : first;
    for (int i = 0; i < GP_LINK_SHOWN; i++) {
        int at_line = first + i, global = 0;
        show(ui.midi_line[i].box, at_line < n);
        if (at_line >= n)
            continue;
        const struct control *l = gp_midi_link(at_line, &global);
        char cc[12] = "", text[72] = "";
        if (l) {
            source_text(cc, sizeof cc, l->key);
            link_text(text, sizeof text, l);
        } else {
            lv_snprintf(text, sizeof text, "%s", T(MSG_GP150_MIDI_ADD));
        }
        set_text(ui.midi_line[i].cc, cc);
        set_text(ui.midi_line[i].text, text);
        set_text(ui.midi_line[i].scope, l ? global ? "G" : "P" : "");
    }
    set_text(ui.midi_note, gp_state.links_full ? T(MSG_GP150_MIDI_FULL) : T(MSG_GP150_MIDI_NOTE));
    set_color(ui.midi_note, gp_state.links_full ? C_CLIP : C_LABEL);
}

static void linked_show(void)
{
    static const uint16_t names[LINK_FIELDS] = { 0, MSG_GP150_LINK_SCOPE, MSG_GP150_LINK_ACTION, MSG_GP150_LINK_TARGET,
                                                 MSG_GP150_LINK_PARAM, MSG_GP150_LINK_MIN, MSG_GP150_LINK_MAX, 0, 0 };
    int global = 0;
    const struct control *l = gp_midi_link(gp_state.link, &global);
    uint8_t fields[LINK_FIELDS];
    int n = l ? gp_midi_fields(l, fields) : 0;
    for (int i = 0; i < LINK_FIELDS; i++) {
        show(ui.field[i].box, i < n);
        if (i >= n)
            continue;
        int f = fields[i];
        char value[72] = "", param[24], low[12];
        uint32_t ink = C_TEXT;
        if (f == LINK_CC)
            source_text(value, sizeof value, l->key);
        else if (f == LINK_SCOPE)
            lv_snprintf(value, sizeof value, "%s", global ? T(MSG_GP150_SCOPE_GLOBAL) : T(MSG_GP150_SCOPE_PRESET));
        else if (f == LINK_ACTION)
            lv_snprintf(value, sizeof value, "%s", act_name(gp_midi_act(l)));
        else if (f == LINK_TARGET)
            target_text(value, sizeof value, l);
        else if (f == LINK_PARAM)
            param_text(value, sizeof value, low, sizeof low, l, l->off);
        else if (f == LINK_MIN || f == LINK_MAX)
            param_text(param, sizeof param, value, sizeof value, l, f == LINK_MIN ? l->off : l->on);
        else if (f == LINK_LEARN)
            lv_snprintf(value, sizeof value, "%s", gp_state.learning ? T(MSG_GP150_LINK_WAITING) : T(MSG_GP150_LINK_LEARN));
        else
            lv_snprintf(value, sizeof value, "%s", T(MSG_GP150_LINK_DELETE));
        if (f == LINK_LEARN)
            ink = gp_state.learning ? C_TUNED : C_ACC;
        else if (f == LINK_DELETE)
            ink = C_CLIP;
        set_text(ui.field[i].name, f == LINK_CC ? T(MSG_GP150_LINK_SOURCE) : names[f] ? T(names[f]) : "");
        set_text(ui.field[i].value, value);
        set_color(ui.field[i].value, ink);
    }
}

/* ---- the global EQ --------------------------------------------------------------------------------------- */

#define EQ_POINTS 60
#define CURVE_X 10
#define CURVE_Y 56
#define CURVE_W 300
#define CURVE_H 104                     /* +-20 dB */
#define BAND_X(i) (3 + (i) * 35)
#define EQ_BOX_Y 189

static lv_point_precise_t eq_points[EQ_POINTS];

static void eq_create(lv_obj_t *p)
{
    static const char *const band[EQ_ITEMS - 1] = { "LC", "LS", "1", "2", "3", "4", "HS", "HC", "LV" };
    lv_obj_set_style_bg_color(p, rgb(C_BG), 0);         /* over the meters of the screens below */
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    at(p, 8, 8, &gp_label_11, C_LABEL, T(MSG_GP150_EQ_TITLE));
    ui.eq_on = frame(p, 266, 3, 48, 22, C_BORDER_OFF, 3);
    lv_obj_set_style_bg_opa(ui.eq_on, LV_OPA_COVER, 0);
    ui.eq_on_text = in(ui.eq_on, &gp_bold_13, C_TEXT, "");
    for (int i = 0; i < EQ_ITEMS - 1; i++) {
        ui.eq_band[i] = frame(p, BAND_X(i), 29, 33, 20, C_BORDER_OFF, 3);
        lv_obj_set_style_bg_opa(ui.eq_band[i], LV_OPA_COVER, 0);
        ui.eq_band_text[i] = in(ui.eq_band[i], &gp_label_11, C_OFF, band[i]);
    }
    rect(p, CURVE_X, CURVE_Y + CURVE_H / 2, CURVE_W, 1, C_LINE);
    ui.eq_curve = lv_line_create(p);
    lv_obj_set_style_line_width(ui.eq_curve, 2, 0);
    lv_obj_set_pos(ui.eq_curve, CURVE_X, CURVE_Y);
    lv_obj_set_size(ui.eq_curve, CURVE_W + 2, CURVE_H + 2);
    ui.eq_title = at(p, 8, 170, &gp_bold_13, C_TEXT, "");
    for (int k = 0; k < 3; k++) {
        lv_obj_t *o = frame(p, 4 + k * 106, EQ_BOX_Y, 100, 46, C_BORDER_OFF, 4);
        ui.eq_box[k] = o;
        ui.eq_name[k] = label(o, &gp_label_11, C_LABEL, "");
        lv_obj_align(ui.eq_name[k], LV_ALIGN_TOP_MID, 0, 3);
        ui.eq_value[k] = label(o, &gp_value_20, C_TEXT, "");
        lv_obj_align(ui.eq_value[k], LV_ALIGN_TOP_MID, 0, 16);
    }
}

static void eq_curve_show(void)
{
    static struct gp_eq drawn = { -1, { 0 } };
    static lv_obj_t *of;
    if (of == ui.eq_curve && !memcmp(&drawn, &gp_eq, sizeof drawn))
        return;
    of = ui.eq_curve;
    drawn = gp_eq;
    float hz = 20.0f;
    for (int i = 0; i < EQ_POINTS; i++, hz *= 1.12420f) {       /* 20 Hz .. 20 kHz by equal ratios */
        float db = global_eq_response_db(gp_eq.p, hz);
        db = db > 20.0f ? 20.0f : db < -20.0f ? -20.0f : db;
        eq_points[i].x = (lv_value_precise_t)(i * CURVE_W / (EQ_POINTS - 1));
        eq_points[i].y = (lv_value_precise_t)(CURVE_H / 2 - (int)(db * (CURVE_H / 2) / 20.0f));
    }
    lv_line_set_points(ui.eq_curve, eq_points, EQ_POINTS);
    lv_obj_invalidate(ui.eq_curve);
}

/* "950 Hz", "2.5 kHz" */
static void hz_text(char *to, size_t n, float hz)
{
    int v = (int)(hz + 0.5f);
    if (v < 1000)
        lv_snprintf(to, n, "%d Hz", v);
    else
        lv_snprintf(to, n, "%d.%d kHz", v / 1000, v % 1000 / 100);
}

static void eq_show(void)
{
    int f = gp_state.focus, stage = f - EQ_ITEM_STAGE;
    eq_curve_show();
    lv_obj_set_style_line_color(ui.eq_curve, rgb(gp_eq.on ? C_ACC : C_OFF), 0);
    set_bg(ui.eq_on, gp_eq.on ? C_ACC : C_BG);
    set_text(ui.eq_on_text, gp_eq.on ? "ON" : "OFF");
    set_color(ui.eq_on_text, gp_eq.on ? C_BG : C_LABEL);
    for (int i = 0; i < EQ_ITEMS - 1; i++) {
        int on = i == GP_EQ_STAGES || gp_eq.p[gp_eq_first(i)] != 0.0f;
        set_bg(ui.eq_band[i], on && i < GP_EQ_STAGES ? C_ACC : C_BG);
        set_color(ui.eq_band_text[i], on && i < GP_EQ_STAGES ? C_BG : C_LABEL);
        set_border(ui.eq_band[i], EQ_ITEM_STAGE + i == f ? C_TEXT : C_BORDER_OFF);
    }
    static const uint16_t names[GP_EQ_STAGES] = { MSG_GP150_EQ_LOCUT, MSG_GP150_EQ_LOSHELF, 0, 0, 0, 0,
                                                  MSG_GP150_EQ_HISHELF, MSG_GP150_EQ_HICUT };
    char value[3][16] = { "", "", "" }, title[32] = "";
    const char *name[3] = { 0, 0, 0 };
    if (f == EQ_ITEM_LEVEL) {
        lv_snprintf(title, sizeof title, "%s", T(MSG_GP150_EQ_LEVEL));
        name[0] = T(MSG_GP150_EQ_LEVEL);
        lv_snprintf(value[0], sizeof value[0], "%d", (int)gp_eq.p[EQ_LEVEL]);
    } else if (stage >= 0 && stage < GP_EQ_STAGES) {
        const float *p = gp_eq.p + gp_eq_first(stage);
        if (names[stage])
            lv_snprintf(title, sizeof title, "%s · %s", T(names[stage]), p[0] != 0.0f ? "ON" : "OFF");
        else
            lv_snprintf(title, sizeof title, "BAND %d · %s", stage - 1, p[0] != 0.0f ? "ON" : "OFF");
        name[0] = "FREQ";
        hz_text(value[0], sizeof value[0], p[1]);
        name[1] = "Q";
        int q = (int)(p[2] * 100.0f + 0.5f);
        lv_snprintf(value[1], sizeof value[1], "%d.%02d", q / 100, q % 100);
        if (gp_eq_has_gain(stage)) {
            int db = (int)(p[3] + (p[3] < 0 ? -0.5f : 0.5f));
            name[2] = "GAIN";
            lv_snprintf(value[2], sizeof value[2], "%s%d dB", db > 0 ? "+" : "", db);
        }
    }
    set_text(ui.eq_title, title);
    for (int k = 0; k < 3; k++) {
        show(ui.eq_box[k], name[k] != 0);
        set_text(ui.eq_name[k], name[k] ? name[k] : "");
        set_text(ui.eq_value[k], value[k]);
    }
}

/* ---- the looper ------------------------------------------------------------------------------------------ */

static void loop_create(lv_obj_t *p)
{
    static const char *const name[LOOPER_ITEMS] = { "REC", "STOP", "UNDO", "CLEAR", "1/2", "REV", "AUTO" };
    static const char *const box[3] = { "E1 REC", "E2 PLAY", "E3" };
    lv_obj_set_style_bg_color(p, rgb(C_BG), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    at(p, 8, 8, &gp_label_11, C_LABEL, "LOOPER");
    at(p, 190, 8, &gp_label_11, C_LABEL, "A REC  B STOP");
    ui.loop_state = at(p, 8, 34, &gp_value_20, C_TEXT, "");
    ui.loop_time = at(p, 8, 64, &gp_bold_13, C_LABEL, "");
    rect(p, 8, 90, 304, 12, C_TRACK);
    ui.loop_fill = rect(p, 8, 90, 1, 12, C_ACC);
    for (int i = 0; i < LOOPER_ITEMS; i++) {
        int x = 8 + (i % 4) * 77, y = 112 + i / 4 * 34;
        ui.loop_item[i] = frame(p, x, y, 73, 28, C_BORDER_OFF, 4);
        lv_obj_set_style_bg_opa(ui.loop_item[i], LV_OPA_COVER, 0);
        ui.loop_text[i] = in(ui.loop_item[i], &gp_bold_13, C_TEXT, name[i]);
    }
    for (int k = 0; k < 3; k++) {
        lv_obj_t *o = frame(p, 4 + k * 106, EQ_BOX_Y, 100, 46, C_BORDER_OFF, 4);
        lv_obj_t *n = label(o, &gp_label_11, C_LABEL, box[k]);
        lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 3);
        ui.loop_value[k] = label(o, &gp_value_20, C_TEXT, "");
        lv_obj_align(ui.loop_value[k], LV_ALIGN_TOP_MID, 0, 16);
    }
}

static void loop_show(void)
{
    struct looper_status st;
    looper_status(&st);
    static const char *const state[] = { "EMPTY", "STOPPED", "", "PLAY", "REC", "DUB" };
    static const uint32_t color[] = { C_LABEL, C_LABEL, C_LABEL, C_TUNED, 0xff4040, 0xffa030 };
    int k = st.state <= LOOP_DUB ? st.state : 0;
    set_text(ui.loop_state, st.armed ? "ARMED" : state[k]);
    set_color(ui.loop_state, color[k]);
    uint32_t len = st.len ? st.len : st.max, pos = st.pos < len ? st.pos : len;
    char time[24];
    lv_snprintf(time, sizeof time, "%d:%02d / %d:%02d", (int)(pos / 48000 / 60), (int)(pos / 48000 % 60),
                (int)(len / 48000 / 60), (int)(len / 48000 % 60));
    set_text(ui.loop_time, time);
    set_width(ui.loop_fill, st.state == LOOP_EMPTY || !len ? 0 : (int)((uint64_t)pos * 304 / len));
    for (int i = 0; i < LOOPER_ITEMS; i++) {
        int on = (i == LOOPER_HALF_ITEM && gp_looper.half) || (i == LOOPER_REV_ITEM && gp_looper.rev) ||
                 (i == LOOPER_AUTO_ITEM && looper_auto());
        set_bg(ui.loop_item[i], on ? C_ACC : C_BG);
        set_color(ui.loop_text[i], on ? C_BG : C_TEXT);
        set_border(ui.loop_item[i], i == gp_state.focus ? C_TEXT : C_BORDER_OFF);
    }
    char v[3][8];
    lv_snprintf(v[0], sizeof v[0], "%d", (int)gp_looper.rec);
    lv_snprintf(v[1], sizeof v[1], "%d", (int)gp_looper.play);
    lv_snprintf(v[2], sizeof v[2], "%s", gp_looper.post ? "POST" : "PRE");
    for (int i = 0; i < 3; i++)
        set_text(ui.loop_value[i], v[i]);
}

static void more_create(lv_obj_t *s)
{
    menu_create(ui.menu = screen_box(s));
    full_create(ui.full = screen_box(s));
    controls_create(ui.controls = screen_box(s));
    tuner_create(ui.tuner = screen_box(s));
    global_create(ui.global = screen_box(s));
    midi_create(ui.midi = screen_box(s));
    linked_create(ui.linked = screen_box(s));
    eq_create(ui.eq = screen_box(s));
    loop_create(ui.loop = screen_box(s));
}

static void full_show(void)
{
    int b = gp_state.sel, n = gp_fx_params(b), rows = gp_app_rows(), row = gp_app_row();
    char text[48];
    char tag[TAG_LEN];
    lv_snprintf(text, sizeof text, "%s · %s%s%s", tag_of(tag, b), gp_fx_name(b), gp_state.full ? " · " : "", gp_state.full ? T(MSG_GP150_NO_DSP) : "");
    set_text(ui.full_title, text);
    set_color(ui.full_title, gp_state.full ? C_CLIP : color_of(b));
    on_show(ui.full_on, ui.full_on_text, b);
    for (int r = 0; r < FULL_ROWS; r++) {
        int used = r < rows && 3 * r < n;
        show(ui.full_row[r], used);
        if (!used)
            continue;
        show(ui.full_mark[r], r == row);
        for (int k = 0; k < 3; k++)
            cell_show(&ui.full_cell[3 * r + k], b, 3 * r + k, "", r == row);
    }
}

static void controls_show(void)
{
    char note[40];
    if (gp_state.foot_full)
        lv_snprintf(note, sizeof note, T(MSG_GP150_FOOT_FULL), gp_state.foot_full == 2 ? 'B' : 'A', GP_FOOT_MAX);
    else
        lv_snprintf(note, sizeof note, "%s", T(MSG_GP150_FOOT_GIVE));
    set_text(ui.controls_note, note);
    set_color(ui.controls_note, gp_state.foot_full ? C_CLIP : C_LABEL);
    for (int i = 0; i < GP_PLACES; i++) {
        int used = i < gp_app_blocks();
        show(ui.member[i].box, used);
        if (!used)
            continue;
        int b = gp_app_block(i);
        char tag[TAG_LEN];
        set_text(ui.member[i].tag, tag_of(tag, b));
        set_color(ui.member[i].tag, color_of(b));
        set_text(ui.member[i].name, gp_fx_name(b));
        for (int f = 0; f < 2; f++) {
            int on = gp_state.stomp_blocks[f] >> b & 1;
            set_bg(ui.member[i].foot[f], on ? C_ACC : C_BG);
            set_border(ui.member[i].foot[f], on ? C_ACC : C_BORDER_OFF);
            set_color(lv_obj_get_child(ui.member[i].foot[f], 0), on ? C_BG : C_OFF);
        }
    }
}

static void tuner_show(void)
{
    static const char names[] = "CCDDEFFGGAAB";
    static const uint8_t sharp[12] = { 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0 };
    char text[32] = "-";
    int valid = gp_status.tuner_valid, note = valid ? gp_status.tuner_note : 0, cents = gp_status.tuner_cents;
    int tuned = valid && cents >= -3 && cents <= 3;
    uint32_t color = !valid ? C_OFF : tuned ? C_TUNED : C_TEXT;
    if (valid)
        lv_snprintf(text, sizeof text, "%c", names[note]);
    set_text(ui.note, text);
    set_color(ui.note, color);
    show(ui.sharp, valid && sharp[note]);
    set_color(ui.sharp, color);
    lv_snprintf(text, sizeof text, "%d", (int)gp_status.tuner_octave);
    set_text(ui.octave, valid ? text : "");
    show(ui.needle, valid);
    lv_obj_set_x(ui.needle, CENT_X(LV_CLAMP(-50, cents, 50)) - 2);
    set_bg(ui.needle, tuned ? C_TUNED : C_ACC);
    lv_snprintf(text, sizeof text, "%d.%d Hz", (int)gp_status.tuner_hz10 / 10, (int)gp_status.tuner_hz10 % 10);
    set_text(ui.hz, valid ? text : "");
    lv_snprintf(text, sizeof text, "%s%d ¢", cents > 0 ? "+" : "", cents);
    set_text(ui.cents, valid ? text : "");
    lv_snprintf(text, sizeof text, T(MSG_GP150_A4_MUTED), (int)gp_state.a4);
    set_text(ui.reference, text);
}

/* the top bar's second line: the volume, and the battery where it is known */
static void volume_text(char *to, size_t n)
{
    unsigned vol = (unsigned)((gp_status.volume * 100 + 127) / 255);
    char level[8];
    battery_text(level, sizeof level);
    gp_battery_step((int)gp_status.battery_mv, (int)gp_status.charging, lv_tick_get());
    if (gp_status.battery_mv)
        lv_snprintf(to, n, "%s · VOL %u", level, vol);
    else
        lv_snprintf(to, n, "VOL %u", vol);
}

static void global_show(void)
{
    char battery[64];
    char value[3][16] = { "", "", "" };
    const char *name[3] = { 0, 0, 0 }, *note = "", *more = "";
    switch (gp_state.focus) {
    case GLOBAL_OUTPUT:
        name[0] = T(MSG_GP150_OUTPUT_R);
        name[1] = T(MSG_GP150_NO_CAB_L);
        name[2] = T(MSG_GP150_NO_CAB_R);
        lv_snprintf(value[0], sizeof value[0], "%s", gp_state.mono_r ? T(MSG_GP150_MONO) : T(MSG_GP150_STEREO));
        lv_snprintf(value[1], sizeof value[1], "%s", gp_state.no_cab & 1 ? T(MSG_GP150_ENABLED) : T(MSG_GP150_DISABLED));
        lv_snprintf(value[2], sizeof value[2], "%s", gp_state.no_cab & 2 ? T(MSG_GP150_ENABLED) : T(MSG_GP150_DISABLED));
        break;
    case GLOBAL_USB:
        name[0] = "REC L (1)";
        name[1] = "REC R (2)";
        lv_snprintf(value[0], sizeof value[0], "%s", gp_state.usb_dry & 1 ? "DRY" : "WET");
        lv_snprintf(value[1], sizeof value[1], "%s", gp_state.usb_dry & 2 ? "DRY" : "WET");
        break;
    case GLOBAL_TEMPO:
        name[0] = "BPM";
        name[1] = T(MSG_GP150_CLICK);
        lv_snprintf(value[0], sizeof value[0], "%d", (int)gp_state.bpm);
        lv_snprintf(value[1], sizeof value[1], "TAP");
        break;
    case GLOBAL_DISPLAY:
        name[0] = T(MSG_GP150_BRIGHTNESS);
        name[1] = T(MSG_GP150_SCREEN_OFF);
        lv_snprintf(value[0], sizeof value[0], "%d%%", (int)gp_state.brightness);
        if (gp_state.screen_off)
            lv_snprintf(value[1], sizeof value[1], "%d min", (int)gp_state.screen_off);
        else
            lv_snprintf(value[1], sizeof value[1], "%s", T(MSG_GP150_NEVER));
        name[2] = T(MSG_GP150_LANGUAGE);
        lv_snprintf(value[2], sizeof value[2], "%s", i18n_lang_names[i18n_lang]);
        break;
    case GLOBAL_FEET:
        name[0] = T(MSG_SHARED_FN_MODE);
        lv_snprintf(value[0], sizeof value[0], "%s", gp_state.stomp == FEET_STOMP ? "STOMP" : gp_state.stomp ? "SCENE" : "PRESET");
        name[1] = "EXP / FS";
        lv_snprintf(value[1], sizeof value[1], "%s", gp_state.jack == JACK_EXP ? "EXP" :
                    gp_state.jack == JACK_MIDI ? "MIDI IN" : "FS1 / FS2");
        break;
    case GLOBAL_TUNER:
        name[0] = "A4";
        lv_snprintf(value[0], sizeof value[0], "%d Hz", (int)gp_state.a4);
        break;
    case GLOBAL_BT:
        name[0] = T(MSG_GP150_RADIO);
        lv_snprintf(value[0], sizeof value[0], "%s", gp_state.bt ? T(MSG_GP150_ENABLED) : T(MSG_GP150_DISABLED));
        break;
    case GLOBAL_ABOUT:
        note = "waveOD " WAVEOD_VERSION " · GP-150";
        more = T(MSG_GP150_FACTORY_EFFECTS);
        if (gp_status.battery_mv) {
            lv_snprintf(battery, sizeof battery, "%s %d%% · %d.%02d V%s%s", T(MSG_GP150_BATTERY),
                        gp_battery_pct() == GP_BATTERY_CALIBRATING ? 0 : gp_battery_pct(), (int)gp_status.battery_mv / 1000,
                        (int)gp_status.battery_mv % 1000 / 10, gp_status.charging ? " · " : "",
                        gp_status.charging ? T(MSG_GP150_CHARGING) : "");
            more = battery;
        }
        break;
    case GLOBAL_RESET:
        if (gp_state.confirm) {
            note = gp_state.wipe ? T(MSG_GP150_AGAIN_ERASE) : T(MSG_GP150_AGAIN_RESET);
        } else if (gp_state.done) {
            note = T(MSG_GP150_DONE);
        } else {
            name[0] = T(MSG_GP150_ERASE);
            lv_snprintf(value[0], sizeof value[0], "%s", gp_state.wipe ? T(MSG_GP150_ALL) : T(MSG_GP150_SETTINGS));
        }
        break;
    case GLOBAL_UPDATE:
        note = gp_state.confirm ? T(MSG_GP150_AGAIN_RESTART) : T(MSG_GP150_CLICK_TWICE);
        more = T(MSG_GP150_FOR_UPDATE);
        break;
    }
    for (int i = 0; i < GLOBAL_ITEMS; i++) {
        int here = i == gp_state.focus, asked = here && gp_state.confirm;
        set_bg(ui.item[i], asked ? C_CLIP : C_BG);
        set_border(ui.item[i], here ? C_ACC : C_BORDER_OFF);
        set_color(ui.item_text[i], asked ? C_BG : here ? C_ACC : C_TEXT);
        uint32_t ink = asked ? C_BG : here ? C_ACC : C_LABEL;
        if (differs(lv_obj_get_style_image_recolor(ui.item_icon[i], 0), ink))
            lv_obj_set_style_image_recolor(ui.item_icon[i], rgb(ink), 0);
    }
    for (int k = 0; k < 3; k++) {
        show(ui.set_box[k], name[k] != 0);
        set_text(ui.set_name[k], name[k] ? name[k] : "");
        set_text(ui.set_value[k], value[k]);
    }
    set_text(ui.set_note, note);
    set_color(ui.set_note, gp_state.confirm ? C_CLIP : C_TEXT);
    set_text(ui.set_more, more);
}

static void more_show(int screen)
{
    show(ui.menu, screen == GP_MENU);
    show(ui.full, screen == GP_FULL);
    show(ui.controls, screen == GP_CONTROLS);
    show(ui.tuner, screen == GP_TUNER);
    show(ui.global, screen == GP_GLOBAL);
    show(ui.midi, screen == GP_MIDI);
    show(ui.linked, screen == GP_LINK);
    show(ui.eq, screen == GP_EQ_SCREEN);
    show(ui.loop, screen == GP_LOOPER);
    if (screen == GP_MENU)
        for (int i = 0; i < MENU_ITEMS; i++) {
            uint32_t ink = i == gp_state.focus ? C_ACC : C_LABEL;
            if (differs(lv_obj_get_style_image_recolor(ui.tile_icon[i], 0), ink))
                lv_obj_set_style_image_recolor(ui.tile_icon[i], rgb(ink), 0);
        }
    else if (screen == GP_FULL)
        full_show();
    else if (screen == GP_CONTROLS)
        controls_show();
    else if (screen == GP_TUNER)
        tuner_show();
    else if (screen == GP_GLOBAL)
        global_show();
    else if (screen == GP_MIDI)
        midi_show();
    else if (screen == GP_LINK)
        linked_show();
    else if (screen == GP_EQ_SCREEN)
        eq_show();
    else if (screen == GP_LOOPER)
        loop_show();
}

/* x, y, width, height, as focus_area */
static lv_area_t more_focus(int screen, int f)
{
    if (screen == GP_MENU)
        return (lv_area_t){ tile_at[f].x - 2, tile_at[f].y - 2, 104, 98 };
    if (screen == GP_FULL)
        return f == FULL_ON ? (lv_area_t){ 264, 1, 52, 28 }
                            : (lv_area_t){ 1, FULL_Y + (f - FULL_ROW) * FULL_H, 318, FULL_H - 2 };
    if (screen == GP_CONTROLS)
        return (lv_area_t){ 2 + (f % 2) * 159, 39 + (f / 2) * 29, 157, 29 };
    if (screen == GP_LOOPER)
        return (lv_area_t){ 7 + (f % 4) * 77, 111 + f / 4 * 34, 75, 30 };
    if (screen == GP_EQ_SCREEN)
        return f == EQ_ITEM_ON ? (lv_area_t){ 264, 1, 52, 26 } : (lv_area_t){ BAND_X(f - 1) - 1, 28, 35, 22 };
    if (screen == GP_MIDI)
        return (lv_area_t){ 1, MIDI_Y - 1 + (f < GP_LINK_SHOWN ? f : GP_LINK_SHOWN - 1) * MIDI_H, 318, MIDI_H };
    if (screen == GP_LINK)
        return (lv_area_t){ 1, FIELD_Y - 1 + f * FIELD_H, 318, FIELD_H + 1 };
    return (lv_area_t){ ITEM_X(f) - 2, ITEM_Y(f) - 2, ITEM_W + 4, ITEM_H + 4 };
}
