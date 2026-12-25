/* See gp_midi.h. */
#include "ui/gp150/gp_midi.h"
#include "ui/gp150/gp_app.h"
#include "platform/sdram.h"

struct gp_links gp_links_preset SDRAM_BSS, gp_links_global SDRAM_BSS;

static const uint8_t functions[] = { FSF_PRESET_DOWN, FSF_PRESET_UP, FSF_TAP, FSF_TUNER, FSF_MODE };
static const uint8_t scenes[] = { 0, 1, 2, 3, SCENE_NEXT, SCENE_PREV };
#define COUNT(a) ((int)(sizeof(a) / sizeof(a)[0]))

int gp_midi_source(int key)
{
    return CK_IS_MIDI(key) ? key - CK_MIDI : key == CK_EXT1 ? SRC_FS1 : key == CK_EXT2 ? SRC_FS2 : SRC_EXP;
}

int gp_midi_key(int source)
{
    return source < SRC_EXP ? CK_MIDI + source : source == SRC_FS1 ? CK_EXT1 : source == SRC_FS2 ? CK_EXT2 : CK_EXP2;
}

void gp_midi_take(struct gp_links *to, const struct preset_controls *from)
{
    to->n = 0;
    for (int i = 0; i < from->count && to->n < GP_LINKS; i++)
        if (CK_IS_MIDI(from->c[i].key) || CK_IS_EXT(from->c[i].key) || from->c[i].key == CK_EXP2)
            to->c[to->n++] = from->c[i];
}

void gp_midi_give(struct preset_controls *to, const struct gp_links *from)
{
    for (int i = 0; i < from->n && to->count < CONTROL_MAX; i++)
        to->c[to->count++] = from->c[i];
}

static void drop(struct gp_links *t, int i)
{
    for (t->n--; i < t->n; i++)
        t->c[i] = t->c[i + 1];
}

void gp_midi_forget(int block)
{
    for (int i = gp_links_preset.n - 1; i >= 0; i--) {
        const struct control *l = &gp_links_preset.c[i];
        if ((l->action == CA_BLOCK || l->action == CA_PARAM) && l->slot == block)
            drop(&gp_links_preset, i);
    }
}

int gp_midi_items(void) { return gp_links_preset.n + gp_links_global.n + 1; }

struct control *gp_midi_link(int i, int *global)
{
    int g = i >= gp_links_preset.n;
    if (g)
        i -= gp_links_preset.n;
    if (global)
        *global = g;
    struct gp_links *t = g ? &gp_links_global : &gp_links_preset;
    return i >= 0 && i < t->n ? &t->c[i] : 0;
}

int gp_midi_act(const struct control *l)
{
    switch (l->action) {
    case CA_BLOCK:  return l->arg ? ACT_BLOCK_INV : ACT_BLOCK;
    case CA_PARAM:  return ACT_PARAM;
    case CA_FN:     return ACT_FN;
    case CA_SCENE:  return ACT_SCENE;
    default:        return ACT_NONE;
    }
}

int gp_midi_param(const struct control *l)
{
    int b = l->slot;
    if (b < 0 || b >= GP_BLOCKS || gp_app_place(b) < 0)
        return -1;
    if (l->flags & CF_ORDER)
        return l->arg < gp_fx_params(b) ? l->arg : -1;
    for (int k = 0; k < gp_fx_params(b); k++)
        if (gp_fx_param_knob(b, k) == l->arg)
            return k;
    return -1;
}

int gp_midi_fields(const struct control *l, uint8_t out[LINK_FIELDS])
{
    int act = gp_midi_act(l), n = 0;
    out[n++] = LINK_CC;
    out[n++] = LINK_SCOPE;
    out[n++] = LINK_ACTION;
    if (act != ACT_NONE)
        out[n++] = LINK_TARGET;
    if (act == ACT_PARAM) {
        out[n++] = LINK_PARAM;
        out[n++] = LINK_MIN;
        out[n++] = LINK_MAX;
    }
    out[n++] = LINK_LEARN;
    out[n++] = LINK_DELETE;
    return n;
}

/* parameter k of the link's block, over its whole range */
static void param_becomes(struct control *l, int k)
{
    int b = l->slot;
    l->off = l->on = 0.0f;
    l->arg = 0;
    l->flags = 0;
    if (b < 0 || k < 0 || k >= gp_fx_params(b))
        return;
    struct gp_param p;
    gp_fx_param(b, k, &p);
    l->arg = (uint8_t)gp_fx_param_knob(b, k);
    l->off = p.min;
    l->on = p.max;
}

static void act_becomes(struct control *l, int act)
{
    int block = l->action == CA_BLOCK || l->action == CA_PARAM ? l->slot : gp_state.sel;
    l->action = act == ACT_PARAM ? CA_PARAM : act == ACT_FN ? CA_FN : act == ACT_SCENE ? CA_SCENE :
                act == ACT_NONE ? CA_NOTHING : CA_BLOCK;
    l->slot = l->action == CA_BLOCK || l->action == CA_PARAM ? (int8_t)block : -1;
    l->arg = act == ACT_BLOCK_INV ? 1 : act == ACT_FN ? functions[0] : 0;
    l->off = l->on = 0.0f;
    if (act == ACT_PARAM)
        param_becomes(l, 0);
}

int gp_midi_add(void)
{
    struct gp_links *t = &gp_links_preset;
    if (t->n >= GP_LINKS || !gp_app_blocks())
        return -1;
    int cc = 80;                        /* the first free one from there: 80.. have no fixed meaning */
    for (int i = 0; i < t->n; i++)
        if (t->c[i].key == CK_MIDI + cc)
            cc++, i = -1;
    struct control *l = &t->c[t->n];
    *l = (struct control){ .key = (uint8_t)(CK_MIDI + cc), .modes = CM_ALL, .when = CW_PRESS, .action = CA_BLOCK,
                           .slot = (int8_t)gp_state.sel };
    return t->n++;
}

void gp_midi_delete(int i)
{
    int global;
    if (!gp_midi_link(i, &global))
        return;
    drop(global ? &gp_links_global : &gp_links_preset, global ? i - gp_links_preset.n : i);
}

static int cycle(int at, int steps, int n) { return ((at + steps) % n + n) % n; }

static int place_of(const uint8_t *of, int n, int value)
{
    for (int i = 0; i < n; i++)
        if (of[i] == value)
            return i;
    return 0;
}

static float moved(float v, int steps, const struct gp_param *p)
{
    v += (float)steps * p->step;
    return v < p->min ? p->min : v > p->max ? p->max : v;
}

int gp_midi_edit(int i, int f, int steps)
{
    int global;
    struct control *l = gp_midi_link(i, &global);
    if (!l || !steps)
        return i;
    int dir = steps > 0 ? 1 : -1;
    if (f == LINK_CC) {
        int src = gp_midi_source(l->key);
        do {                            /* 0 and the tempo pair take no links */
            src += steps;
            src = src < 1 ? 1 : src > SRC_LAST ? SRC_LAST : src;
            steps = dir;
        } while (src < SRC_EXP && !CK_MIDI_CC_OK(src));
        l->key = (uint8_t)gp_midi_key(src);
    } else if (f == LINK_SCOPE) {
        struct gp_links *to = dir > 0 ? &gp_links_global : &gp_links_preset;
        if ((dir > 0) == global || to->n >= GP_LINKS)
            return i;
        struct control moving = *l;
        gp_midi_delete(i);
        to->c[to->n++] = moving;
        return to == &gp_links_preset ? to->n - 1 : gp_links_preset.n + to->n - 1;
    } else if (f == LINK_ACTION) {
        act_becomes(l, cycle(gp_midi_act(l), dir, ACT_COUNT));
    } else if (f == LINK_TARGET) {
        if (l->action == CA_FN) {
            l->arg = functions[cycle(place_of(functions, COUNT(functions), l->arg), dir, COUNT(functions))];
        } else if (l->action == CA_SCENE) {
            l->arg = scenes[cycle(place_of(scenes, COUNT(scenes), l->arg), dir, COUNT(scenes))];
        } else if (gp_app_blocks()) {
            int k = 0, n = gp_app_blocks();
            while (k < n && gp_app_block(k) != l->slot)
                k++;
            l->slot = (int8_t)gp_app_block(k == n ? 0 : cycle(k, dir, n));
            if (l->action == CA_PARAM)
                param_becomes(l, 0);
        }
    } else if (f == LINK_PARAM) {
        int n = l->slot >= 0 ? gp_fx_params(l->slot) : 0, k = gp_midi_param(l);
        if (n)
            param_becomes(l, k < 0 ? 0 : cycle(k, dir, n));
    } else if (f == LINK_MIN || f == LINK_MAX) {
        int k = gp_midi_param(l);
        if (k < 0)
            return i;
        struct gp_param p;
        gp_fx_param(l->slot, k, &p);
        float *v = f == LINK_MIN ? &l->off : &l->on;
        *v = moved(*v, steps, &p);
    }
    return i;
}
