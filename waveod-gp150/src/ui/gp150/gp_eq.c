/* See gp_eq.h. */
#include "ui/gp150/gp_eq.h"
#include "platform/sdram.h"

struct gp_eq gp_eq SDRAM_BSS;

static const uint8_t first[GP_EQ_STAGES] = { EQ_LOCUT_ON, EQ_LOSHELF_ON, EQ_B1_ON, EQ_B2_ON, EQ_B3_ON, EQ_B4_ON,
                                             EQ_HISHELF_ON, EQ_HICUT_ON };

void gp_eq_defaults(void)
{
    gp_eq.on = 0;
    for (int k = 0; k < EQ_PARAMS; k++)
        gp_eq.p[k] = eq_param_ranges[k].def;
}

int gp_eq_first(int stage) { return first[stage]; }
int gp_eq_has_gain(int stage) { return stage > 0 && stage < GP_EQ_STAGES - 1; }

void gp_eq_click(int item)
{
    if (item == EQ_ITEM_ON)
        gp_eq.on = !gp_eq.on;
    else if (item >= EQ_ITEM_STAGE && item < EQ_ITEM_LEVEL) {
        float *on = &gp_eq.p[first[item - EQ_ITEM_STAGE]];
        *on = *on != 0.0f ? 0.0f : 1.0f;
    }
}

/* parameter k moved by `steps`, as waveod's screen (model/globals.c): a frequency by about 2 % a step */
static void nudge(int k, int steps)
{
    const struct eq_param_range *r = &eq_param_ranges[k];
    float step = r->step < 0 ? -r->step : r->step;
    if (r->max - r->min > 1000.0f) {
        float d = gp_eq.p[k] * 0.02f;
        step = d < 1.0f ? 1.0f : (float)(int)(d + 0.5f);
    }
    float v = gp_eq.p[k] + (float)steps * step;
    if (step >= 1.0f)
        v = (float)(int)(v + (v >= 0 ? 0.5f : -0.5f));
    else
        v = (float)(int)(v * 10.0f + (v >= 0 ? 0.5f : -0.5f)) * 0.1f;     /* Q in tenths */
    gp_eq.p[k] = v < r->min ? r->min : v > r->max ? r->max : v;
}

void gp_eq_turn(int item, int encoder, int steps)
{
    if (item == EQ_ITEM_LEVEL) {
        if (encoder == 1)
            nudge(EQ_LEVEL, steps);
        return;
    }
    if (item < EQ_ITEM_STAGE || item >= EQ_ITEM_LEVEL)
        return;
    int stage = item - EQ_ITEM_STAGE;
    if (encoder < 3 || gp_eq_has_gain(stage))
        nudge(first[stage] + encoder, steps);
}
