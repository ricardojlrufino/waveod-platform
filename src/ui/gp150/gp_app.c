/* See gp_app.h. */
#include "ui/gp150/gp_app.h"

#define FAST_MS 60                      /* detents closer than this on a range of more than 200 steps */
#define FAST_STEPS 20

struct gp_state gp_state;
struct gp_status gp_status;

static struct {
    int home_focus, edit_focus;
    int e0, e0_held, back, back_held;
    uint32_t e0_at, back_at, turned_at[4];
} s;

int gp_app_rows(void)
{
    int n = gp_fx_params(gp_state.block);
    return n > 3 ? (n + 2) / 3 : 1;
}

static int items(void)
{
    return gp_state.screen == GP_HOME ? HOME_BLOCK + GP_BLOCKS : EDIT_ROW + gp_app_rows();
}

static void go_home(void)
{
    if (gp_state.screen == GP_HOME)
        return;
    s.edit_focus = gp_state.focus;
    gp_state.screen = GP_HOME;
    gp_state.focus = s.home_focus;
}

static void edit(int block, int focus)
{
    if (gp_state.screen == GP_HOME)
        s.home_focus = gp_state.focus;
    if (block != gp_state.block)
        gp_state.row = 0;
    gp_state.screen = GP_EDIT;
    gp_state.block = block;
    gp_state.focus = focus;
}

static void select(int block, int on)
{
    gp_state.loaded = block;
    gp_state.on = on;
    gp_fx_select(block, on);
}

static void toggle(int block)
{
    select(block, block == gp_state.loaded ? !gp_state.on : 1);
}

/* the block a long press of E0 switches, -1 = the item has none */
static int held_block(void)
{
    int f = gp_state.focus;
    if (gp_state.screen == GP_HOME)
        return f >= HOME_BLOCK ? f - HOME_BLOCK : -1;
    return f >= EDIT_TAB && f < EDIT_TAB + GP_BLOCKS ? f - EDIT_TAB : -1;
}

static void click(void)
{
    int f = gp_state.focus;
    if (gp_state.screen == GP_HOME) {
        if (f >= HOME_BLOCK)            /* menu and preset list: not there yet */
            edit(f - HOME_BLOCK, EDIT_MODEL);
        return;
    }
    if (f == EDIT_BACK)
        go_home();
    else if (f >= EDIT_TAB && f < EDIT_TAB + GP_BLOCKS)
        edit(f - EDIT_TAB, f);
    else if (f == EDIT_ON)
        toggle(gp_state.block);
    else if (f >= EDIT_ROW)
        gp_state.row = f - EDIT_ROW;    /* the model list (EDIT_MODEL): not there yet */
}

void gp_app_init(void)
{
    gp_state = (struct gp_state){ .screen = GP_HOME, .focus = HOME_BLOCK };
    s.home_focus = HOME_BLOCK;
    select(0, 1);
}

void gp_app_turn(int encoder, int steps, uint32_t now_ms)
{
    if (encoder == 0) {
        int n = items();
        gp_state.focus = ((gp_state.focus + steps) % n + n) % n;
        s.e0_held = 1;                  /* turned while pressed: neither a click nor a long press */
        gp_state.hold = 0;
        return;
    }
    int home = gp_state.screen == GP_HOME;
    int block = home ? gp_state.loaded : gp_state.block;
    int k = (home ? 0 : 3 * gp_state.row) + encoder - 1;
    if (k >= gp_fx_params(block))
        return;
    struct gp_param p;
    gp_fx_param(block, k, &p);
    if ((p.max - p.min) / p.step > 200.0f && now_ms - s.turned_at[encoder] < FAST_MS)
        steps *= FAST_STEPS;
    s.turned_at[encoder] = now_ms;
    gp_fx_turn(block, k, steps);
}

void gp_app_keys(int e0_down, int back_down, uint32_t now_ms)
{
    if (e0_down && !s.e0) {
        s.e0_at = now_ms;
        s.e0_held = 0;
    }
    gp_state.hold = 0;
    if (e0_down && !s.e0_held && held_block() >= 0) {
        uint32_t t = now_ms - s.e0_at;
        if (t >= GP_HOLD_MS) {
            s.e0_held = 1;
            toggle(held_block());
        } else {
            gp_state.hold = (int32_t)(t * 100 / GP_HOLD_MS);
        }
    }
    if (!e0_down && s.e0 && !s.e0_held)
        click();
    s.e0 = e0_down;

    if (back_down && !s.back) {
        s.back_at = now_ms;
        s.back_held = 0;
    }
    if (back_down && !s.back_held && now_ms - s.back_at >= GP_HOLD_MS) {
        s.back_held = 1;
        go_home();
    }
    if (!back_down && s.back && !s.back_held)
        go_home();                      /* one level up: so far the only one */
    s.back = back_down;
}

void gp_app_foot_a(void) { select(gp_state.loaded, !gp_state.on); }

void gp_app_foot_b(void) { select((gp_state.loaded + 1) % GP_BLOCKS, 1); }

/* -60..0 dB, 2 dB a segment, falling one segment a call */
static int segments(float peak, int old)
{
    union { float f; uint32_t u; } v = { .f = peak };
    float db = peak > 0.0f ? ((float)v.u * 1.1920929e-7f - 126.94f) * 6.0206f : -100.0f;
    int n = db > -60.0f ? (int)((db + 60.0f) / 2.0f) : 0;
    n = n > 30 ? 30 : n;
    return n >= old ? n : old - 1;
}

void gp_app_meters(float in, float out)
{
    gp_status.meter_in = segments(in, gp_status.meter_in);
    gp_status.meter_out = segments(out, gp_status.meter_out);
}
