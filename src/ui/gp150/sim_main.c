/*
 * PC simulator of the GP-150 screens: gp_app.c and gp_ui.c on a 320 x 240 RGB565 display, as on the pedal.
 *
 *   gp150-sim OUTDIR < script          one command per line:
 *     e0 N / e1 N / e2 N / e3 N    detents of an encoder (negative = left)
 *     click / hold [MS] / back / backhold      E0 and BACK
 *     a / b                        footswitches
 *     vol V (0..255) / dsp P / meters IN OUT (0..1)
 *     shot NAME                    OUTDIR/NAME.png
 *   without a script on the input: the home and the edit screen.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host/host.h"
#include "lvgl.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_ui.h"

static uint16_t panel[GP_UI_W * GP_UI_H], draw[GP_UI_W * 48];
static uint32_t now;

/* names and ranges for the pictures only: the pedal reads them from the effect library */
static struct { const char *tab, *name; int n; struct gp_param p[4]; } effects[GP_BLOCKS] = {
    { "DRV", "Green OD", 3, { { "Gain", 0, 100, 1, 40 }, { "Tone", 0, 100, 1, 70 }, { "Volume", 0, 100, 1, 50 } } },
    { "MOD", "G-Chorus", 3, { { "Depth", 0, 100, 1, 50 }, { "Rate", 0.1f, 10, 0.1f, 0.5f },
                              { "Volume", 0, 100, 1, 50 } } },
    { "DLY", "Pure", 4, { { "Mix", 0, 100, 1, 20 }, { "Time", 20, 4000, 1, 500 }, { "Feedback", 0, 100, 1, 50 },
                          { "Trail", 0, 1, 1, 1 } } },
    { "RVB", "Hall", 4, { { "Mix", 0, 100, 1, 30 }, { "Pre Delay", 0, 100, 1, 50 }, { "Decay", 0, 100, 1, 50 },
                          { "Trail", 0, 1, 1, 0 } } },
};

const char *gp_fx_tab(int b) { return effects[b].tab; }
const char *gp_fx_name(int b) { return effects[b].name; }
int gp_fx_params(int b) { return effects[b].n; }
void gp_fx_param(int b, int k, struct gp_param *out) { *out = effects[b].p[k]; }
void gp_fx_select(int b, int on) { (void)b; (void)on; }

int gp_fx_turn(int b, int k, int steps)
{
    struct gp_param *p = &effects[b].p[k];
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
        gp_app_keys(e0, back, now);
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
        } else if (sscanf(line, "shot %63s", name) == 1) {
            if (shot(dir, name))
                return 1;
        } else if (line[0] && line[0] != '#') {
            fprintf(stderr, "unknown command: %s\n", line);
            return 1;
        }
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
