/* See gp_battery.h. */
#include "ui/gp150/gp_battery.h"

static const struct { int16_t mv; uint8_t pct; } curve[] = {
    { 3300, 0 }, { 3550, 8 }, { 3680, 25 }, { 3770, 45 }, { 3870, 62 }, { 3980, 78 }, { 4080, 90 }, { 4160, 100 } };
#define POINTS ((int)(sizeof curve / sizeof curve[0]))

int gp_battery_soc(int mv)
{
    if (mv <= curve[0].mv)
        return 0;
    for (int i = 1; i < POINTS; i++)
        if (mv < curve[i].mv)
            return curve[i - 1].pct + (mv - curve[i - 1].mv) * (curve[i].pct - curve[i - 1].pct) / (curve[i].mv - curve[i - 1].mv);
    return 100;
}

int gp_battery_mv(int pct)
{
    if (pct <= 0)
        return curve[0].mv;
    for (int i = 1; i < POINTS; i++)
        if (pct <= curve[i].pct)
            return curve[i - 1].mv + (pct - curve[i - 1].pct) * (curve[i].mv - curve[i - 1].mv) / (curve[i].pct - curve[i - 1].pct);
    return curve[POINTS - 1].mv;
}

#define BOOT_MS      1500
#define PIN_MS       1000               /* the pin must hold a new value this long */
#define SETTLE_MS    3000
#define STEP_UP_MS   25000
#define DONE_MS      6000
#define TOP_MS       180000
#define DROP_MIN     80                 /* mV the charger adds to the voltage */
#define DROP_MAX     260

static struct {
    int seeded, last_ok;
    uint32_t last, boot, step, settle, unplug, done_hold, top_hold, pin_hold;
    float filt, before_plug, drop;
    int pct, anchor, pin, raw, charging, full, was_charging;
} g = { .pct = GP_BATTERY_CALIBRATING };

int gp_battery_pct(void) { return g.pct; }
int gp_battery_charging(void) { return g.charging; }
int gp_battery_full(void) { return g.full; }

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void gp_battery_step(int mv, int charging_pin, uint32_t now)
{
    if (mv <= 0)
        return;
    uint32_t dt = g.last_ok ? now - g.last : 1;
    g.last = now;
    g.last_ok = 1;
    dt = dt < 1 ? 1 : dt > 5000 ? 5000 : dt;

    int first = !g.boot && !g.seeded && g.filt == 0.0f;
    if (first) {
        g.filt = (float)mv;
        g.pin = g.raw = charging_pin;
    }
    /* the pin, debounced */
    if (charging_pin != g.pin) {
        g.pin_hold = charging_pin == g.raw ? g.pin_hold + dt : dt;
        if (g.pin_hold >= PIN_MS) {
            g.pin = charging_pin;
            g.pin_hold = 0;
        }
    } else {
        g.pin_hold = 0;
    }
    g.raw = charging_pin;

    int plugged = g.pin;
    float tau = !g.seeded ? 500.0f : (plugged && g.settle < SETTLE_MS) || (!plugged && g.unplug) ? 450.0f : 4000.0f;
    g.filt += ((float)clamp(mv, 3000, 4250) - g.filt) * (float)dt / (tau + (float)dt);

    if (g.seeded) {
        if (plugged && !g.was_charging) {                       /* plugged in */
            g.settle = 0;
            g.unplug = 0;
            g.step = 0;
            g.done_hold = g.top_hold = 0;
            g.full = 0;
            g.anchor = g.pct > 99 ? 99 : g.pct;
            g.drop = 140.0f;
        } else if (!plugged && g.was_charging) {                /* unplugged */
            g.full = 0;
            g.settle = 0;
            g.unplug = SETTLE_MS;
            g.step = 0;
            g.done_hold = g.top_hold = 0;
        }
    }
    g.was_charging = plugged;
    g.charging = plugged && !g.full;

    int settling = plugged && g.seeded && g.settle < SETTLE_MS;
    if (settling) {
        g.settle += dt;
        float d = g.filt - g.before_plug;
        g.drop = d < DROP_MIN ? DROP_MIN : d > DROP_MAX ? DROP_MAX : d;
    } else if (!plugged) {
        g.before_plug = g.filt;
    }

    if (!g.seeded) {                                            /* calibrating */
        g.boot += dt;
        if (g.boot >= BOOT_MS) {
            g.seeded = 1;
            g.before_plug = g.filt;
            g.pct = gp_battery_soc((int)(g.filt + 0.5f));
            if (plugged && g.pct > 99)
                g.pct = 99;
            g.step = 0;
        }
        return;
    }

    /* charging is over: released after charging, at the top for a while */
    if (!plugged || g.filt < 4090.0f) {
        g.full = 0;
        g.done_hold = g.top_hold = 0;
    } else if (g.charging) {
        g.done_hold = 0;
        g.top_hold = mv >= 4185 ? g.top_hold + dt : 0;
        if (g.top_hold >= TOP_MS)
            g.full = 1;
    }
    if (plugged && !g.full && !g.charging) {
        g.done_hold = g.filt >= 4155.0f ? g.done_hold + dt : 0;
        if (g.done_hold >= DONE_MS)
            g.full = 1;
    }
    /* the pin released while plugged: not charging any more */
    g.charging = plugged && !g.full;

    int comp = (int)(g.filt + 0.5f);
    if (g.charging)
        comp = clamp((int)(g.filt - g.drop + 0.5f), 3000, 4200);
    int soc = gp_battery_soc(comp);
    g.step += dt;

    if (g.full) {
        g.pct = 100;
        g.step = 0;
    } else if (g.charging) {
        if (settling) {
            g.pct = g.anchor;
            g.step = 0;
            return;
        }
        if (g.pct > 99)
            g.pct = 99;
        if (g.pct < 99 && g.step >= STEP_UP_MS && soc >= g.pct + 1 && comp >= gp_battery_mv(g.pct + 1) + 6) {
            g.pct++;
            g.step = 0;
        }
    } else {
        if (g.unplug) {
            g.unplug = g.unplug > dt ? g.unplug - dt : 0;
            g.step = 0;
            return;
        }
        if (g.pct > soc) {
            uint32_t every = g.pct - soc > 2 ? 1000 : 8000;
            if (g.step >= every && gp_battery_soc(comp - 6) < g.pct) {
                g.pct--;
                g.step = 0;
            }
        }
    }
}
