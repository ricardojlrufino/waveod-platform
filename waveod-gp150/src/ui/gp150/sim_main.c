/*
 * PC simulator of the GP-150 screens: gp_app.c and gp_ui.c on a 320 x 240 RGB565 display, as on the pedal.
 *
 *   gp150-sim OUTDIR < script          one command per line:
 *     e0 N / e1 N / e2 N / e3 N    detents of an encoder (negative = left)
 *     click / hold [MS] / back / backhold / edit      E0, BACK, EDIT and SAVE
 *     a / b / ah / bh / ab         footswitches, pressed or held, or both
 *     bt / btstate N               the BT key; the radio 0 off, 1 asked, 2 on, 3 connected
 *     note N OCTAVE CENTS HZ10     what the tuner hears (N: 0 = C); "note" alone: nothing
 *     vol V (0..255) / dsp P / meters IN OUT (0..1)
 *     shot NAME                    OUTDIR/NAME.png
 *     reboot                       power off and on: the flash (the preset store) stays
 *     cut N                        the power fails in the middle of the Nth erase or program from here
 *     name N                       prints the name of preset N (from 0)
 *   the second argument is a file that keeps the flash between runs.
 *   without a script on the input: the home and the edit screen.
 */
#include "ui/gp150/gp_battery.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host/host.h"
#include "lvgl.h"
#include "ui/gp150/gp_app.h"
#include "ui/i18n.h"
#include "ui/gp150/gp_ui.h"
#include "platform/flash.h"

static uint16_t panel[GP_UI_W * GP_UI_H], draw[GP_UI_W * 48];
static uint32_t now;

/* the preset store's area of the flash; budget: operations left before the power fails, -1 = it does not */
static uint8_t flash[GP_STORE_SIZE];
static int budget = -1;

const uint8_t *flash_ptr(uint32_t offset, uint32_t len)
{
    if (offset < GP_STORE_AT || offset - GP_STORE_AT > GP_STORE_SIZE || len > GP_STORE_SIZE - (offset - GP_STORE_AT))
        return 0;
    return flash + (offset - GP_STORE_AT);
}

/* how much of an operation of `len` bytes still happens */
static uint32_t powered(uint32_t len)
{
    if (budget < 0)
        return len;
    if (!budget)
        return 0;
    return --budget ? len : len / 2;
}

int flash_erase_sector(uint32_t offset)
{
    if (!flash_ptr(offset, FLASH_SECTOR_SIZE) || offset % FLASH_SECTOR_SIZE)
        return -1;
    uint32_t n = powered(FLASH_SECTOR_SIZE);
    memset(flash + (offset - GP_STORE_AT), 0xff, n);
    return n == FLASH_SECTOR_SIZE ? 0 : -1;
}

int flash_program(uint32_t offset, const void *data, uint32_t len)
{
    if (!flash_ptr(offset, len))
        return -1;
    uint32_t n = powered(len);
    for (uint32_t i = 0; i < n; i++)            /* NOR: bits only go to 0 */
        flash[offset - GP_STORE_AT + i] &= ((const uint8_t *)data)[i];
    return n == len && !memcmp(flash + (offset - GP_STORE_AT), data, len) ? 0 : -1;
}

/* names and ranges for the pictures only: the pedal reads them from the effect library */
struct fake { const char *type, *name; int cost; };
#define PARAMS 4
static const struct fake fakes[GP_BLOCKS][6] = {
    { { "Comp", "Comp", 6 }, { "Boost", "Boost", 4 }, { "OD", "OD", 8 } },
    { { "Wah", "V-Wah", 5 }, { "Wah", "C-Wah", 5 } },
    { { "OD", "Green OD", 9 }, { "OD", "Blues OD", 9 }, { "Fuzz", "Red Haze", 8 }, { "Distortion", "Plexi Drive", 10 } },
    { { 0 } },
    { { "Clean", "Tweedy", 30 }, { "Clean", "Dark Twin", 31 }, { "Drive", "UK 800", 40 }, { "Hi Gain", "Mess DualV", 52 } },
    { { "Gate", "Gate 1", 2 }, { "Gate", "Gate 2", 2 } },
    { { "Guitarra", "TWD 1x8", 18 }, { "Guitarra", "Dark 2x12", 18 }, { "Acústico", "AC", 18 } },
    { { "EQ", "Guitar EQ 1", 5 } },
    { { "Chorus", "G-Chorus", 6 }, { "Phaser", "M-Phaser", 6 } },
    { { "Delay", "Pure", 2 }, { "Delay", "Analog", 5 } },
    { { "Reverb", "Hall", 7 }, { "Reverb", "Church", 9 } },
    { { "Volume", "Volume", 1 } },
};
static const struct gp_param defaults[PARAMS] = {
    { "Gain", 0, 100, 1, 40, 0 }, { "Tone", 0, 100, 1, 70, 0 }, { "Volume", 0, 100, 1, 50, 0 }, { "Trail", 0, 1, 1, 0, 0 },
};
static int chosen[GP_BLOCKS];
static int menu_of[GP_BLOCKS] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
static struct gp_param params[GP_BLOCKS][PARAMS];

int gp_fx_menu(int b) { return menu_of[b]; }

int gp_fx_assign(int b, int menu)
{
    if (menu != menu_of[b]) {
        menu_of[b] = menu;
        chosen[b] = 0;
        memcpy(params[b], defaults, sizeof defaults);
    }
    return 0;
}

int gp_fx_models(int b)
{
    int n = 0;
    while (menu_of[b] >= 0 && n < 6 && fakes[menu_of[b]][n].name)
        n++;
    return n;
}

const char *gp_fx_model_name(int b, int i) { return fakes[menu_of[b]][i].name; }
const char *gp_fx_model_type(int b, int i) { return fakes[menu_of[b]][i].type; }
int gp_fx_model_cost(int b, int i) { return fakes[menu_of[b]][i].cost; }
int gp_fx_model(int b) { return chosen[b]; }
uint32_t gp_fx_model_id(int b, int i) { return (uint32_t)(b << 8 | i); }

uint32_t gp_fx_cab_id(int i) { return (uint32_t)i; }

int gp_fx_set_knob(int b, int knob, float value)
{
    int changed = knob < PARAMS && params[b][knob].value != value;
    if (changed)
        params[b][knob].value = value;
    return changed;
}

void gp_fx_knobs(int b, float out[GP_KNOBS])
{
    for (int i = 0; i < GP_KNOBS; i++)
        out[i] = i < PARAMS ? params[b][i].value : 0.0f;
}

void gp_fx_set_knobs(int b, const float in[GP_KNOBS])
{
    for (int i = 0; i < PARAMS; i++)
        params[b][i].value = in[i];
}

void gp_fx_load(int b, int i) { chosen[b] = i; memcpy(params[b], defaults, sizeof defaults); }
const char *gp_fx_name(int b) { return gp_fx_models(b) ? fakes[menu_of[b]][chosen[b]].name : T(MSG_GP150_NO_MODEL); }
int gp_fx_cost(int b) { return gp_fx_models(b) ? fakes[menu_of[b]][chosen[b]].cost : 0; }
int gp_fx_params(int b) { return gp_fx_models(b) ? (menu_of[b] == 11 ? 1 : PARAMS) : 0; }
void gp_fx_param(int b, int k, struct gp_param *out) { *out = params[b][k]; }
void gp_fx_enable(int b, int on) { (void)b; (void)on; }
void gp_fx_order(const uint8_t *blocks, int n, const struct chain_prog *prog) { (void)blocks; (void)n; (void)prog; }
int gp_fx_param_knob(int b, int k) { (void)b; return k; }
void gp_fx_set(int b, int k, float value) { params[b][k].value = value; }
void gp_fx_outputs(int mono_r, int no_cab) { (void)mono_r; (void)no_cab; }
void gp_fx_tempo(int bpm) { (void)bpm; }
void gp_jack(int mode) { (void)mode; }
void gp_fx_mute(int on) { (void)on; }

int gp_fx_turn(int b, int k, int steps)
{
    struct gp_param *p = &params[b][k];
    float v = p->value + (float)steps * p->step, old = p->value;
    p->value = v < p->min ? p->min : v > p->max ? p->max : v;
    return p->value != old;
}

static uint32_t ticks(void) { return now; }

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    const uint16_t *src = (const uint16_t *)px;
    for (int y = a->y1; y <= a->y2; y++, src += a->x2 - a->x1 + 1)
        memcpy(&panel[y * GP_UI_W + a->x1], src, (size_t)(a->x2 - a->x1 + 1) * 2);
    lv_display_flush_ready(d);
}

static void keys(int e0, int back, int ms)
{
    for (int t = 0; t < ms; t += 10, now += 10)
        gp_app_keys(e0, back, 0, 0, now);
}

static int shot(const char *dir, const char *name)
{
    static uint32_t xrgb[GP_UI_W * GP_UI_H];
    gp_ui_show();
    lv_refr_now(NULL);
    for (int i = 0; i < GP_UI_W * GP_UI_H; i++) {
        uint32_t v = panel[i];
        xrgb[i] = (v >> 11) * 255 / 31 << 16 | (v >> 5 & 63) * 255 / 63 << 8 | (v & 31) * 255 / 31;
    }
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.png", dir, name);
    if (png_write_xrgb(path, xrgb, GP_UI_W, GP_UI_H)) {
        fprintf(stderr, "cannot write %s\n", path);
        return 1;
    }
    printf("%s\n", path);
    return 0;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    lv_init();
    lv_tick_set_cb(ticks);
    lv_display_t *d = lv_display_create(GP_UI_W, GP_UI_H);
    lv_display_set_buffers(d, draw, NULL, sizeof draw, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush);
    for (int i = 0; i < GP_BLOCKS; i++)
        memcpy(params[i], defaults, sizeof defaults);
    memset(flash, 0xff, sizeof flash);
    if (argc > 2) {
        FILE *f = fopen(argv[2], "rb");
        if (f) {
            if (fread(flash, 1, sizeof flash, f) != sizeof flash)
                fprintf(stderr, "%s: short\n", argv[2]);
            fclose(f);
        }
    }
    gp_app_init();
    gp_ui_create();
    gp_status = (struct gp_status){ .volume = 102, .audio_running = 1, .outputs_released = 1 };

    char line[128], name[64];
    int commands = 0, a, e;
    float in, out;
    while (fgets(line, sizeof line, stdin)) {
        commands++;
        gp_ui_show();                   /* as the pedal, which draws between inputs */
        line[strcspn(line, "\r\n")] = 0;
        if (sscanf(line, "e%d %d", &e, &a) == 2 && e >= 0 && e < 4) {
            for (int i = 0; i < abs(a); i++, now += 100)
                gp_app_turn(e, a > 0 ? 1 : -1, now);
        } else if (!strcmp(line, "click")) {
            keys(1, 0, 100);
            keys(0, 0, 100);
        } else if (!strncmp(line, "hold", 4)) {
            keys(1, 0, sscanf(line + 4, "%d", &a) == 1 ? a : 600);
            if (!line[4])               /* "hold MS" leaves it down: for a picture of the bar */
                keys(0, 0, 100);
        } else if (!strcmp(line, "back") || !strcmp(line, "backhold")) {
            keys(0, 1, line[4] ? 600 : 100);
            keys(0, 0, 100);
        } else if (!strcmp(line, "edit") || !strcmp(line, "save")) {
            gp_app_keys(0, 0, line[0] == 'e', line[0] == 's', now);
            gp_app_keys(0, 0, 0, 0, now += 100);
        } else if (!strcmp(line, "ah") || !strcmp(line, "bh")) {
            gp_app_foot_hold(line[0] == 'b');
        } else if (!strcmp(line, "ab")) {
            gp_app_foot_both();
        } else if (!strcmp(line, "note")) {
            gp_status.tuner_valid = 0;
        } else if (sscanf(line, "note %d %d %d %d", &gp_status.tuner_note, &gp_status.tuner_octave,
                          &gp_status.tuner_cents, &gp_status.tuner_hz10) == 4) {
            gp_status.tuner_valid = 1;
        } else if (sscanf(line, "wait %d", &a) == 1) {       /* nothing touched for that long */
            gp_app_keys(0, 0, 0, 0, now);
            gp_app_keys(0, 0, 0, 0, now += (uint32_t)a);
            printf("dark %d\n", (int)gp_state.dark);
        } else if (!strcmp(line, "global")) {
            gp_app_global();
        } else if (sscanf(line, "battery %d", &a) == 1) {
            gp_status.battery_mv = a;
        } else if (sscanf(line, "charge %d", &a) == 1) {
            gp_status.charging = a;
        } else if (sscanf(line, "soak %d", &a) == 1) {          /* seconds with the voltage and pin as they are */
            for (int t = 0; t < a; t++)
                gp_battery_step((int)gp_status.battery_mv, (int)gp_status.charging, now += 1000);
            printf("battery %d charging %d\n", gp_battery_pct(), gp_battery_charging());
        } else if (sscanf(line, "ext %d", &a) == 1) {
            gp_app_ext(a);
        } else if (sscanf(line, "pedal %d", &a) == 1) {
            gp_app_pedal(a);
        } else if (!strcmp(line, "bt")) {
            gp_app_bt();
            gp_status.bt = gp_state.bt;                 /* asked; "btstate" says what the module answered */
        } else if (!strncmp(line, "btstate ", 8)) {
            gp_status.bt = atoi(line + 8);
        } else if (!strcmp(line, "a")) {
            gp_app_foot_a();
        } else if (!strcmp(line, "b")) {
            gp_app_foot_b();
        } else if (sscanf(line, "vol %d", &a) == 1) {
            gp_status.volume = (uint32_t)a;
        } else if (sscanf(line, "dsp %d", &a) == 1) {
            gp_status.dsp = (uint32_t)a;
        } else if (sscanf(line, "meters %f %f", &in, &out) == 2) {
            gp_app_meters(in, out);
        } else if (!strcmp(line, "reboot")) {
            budget = -1;
            memset(chosen, 0, sizeof chosen);
            memset(menu_of, 0xff, sizeof menu_of);
            for (int i = 0; i < GP_BLOCKS; i++)
                memcpy(params[i], defaults, sizeof defaults);
            gp_app_init();
        } else if (sscanf(line, "cut %d", &a) == 1) {
            budget = a;
        } else if (sscanf(line, "name %d", &a) == 1) {
            char preset[PRESET_NAME_LEN + 1];
            gp_presets_name(a, preset);
            printf("name %d %s\n", a, preset);
        } else if (sscanf(line, "shot %63s", name) == 1) {
            if (shot(dir, name))
                return 1;
        } else if (line[0] && line[0] != '#') {
            fprintf(stderr, "unknown command: %s\n", line);
            return 1;
        }
    }
    if (argc > 2) {
        FILE *f = fopen(argv[2], "wb");
        if (!f || fwrite(flash, 1, sizeof flash, f) != sizeof flash)
            return 1;
        fclose(f);
    }
    if (!commands) {
        if (shot(dir, "inicial"))
            return 1;
        keys(1, 0, 100);
        keys(0, 0, 100);
        return shot(dir, "edicao");
    }
    return 0;
}
