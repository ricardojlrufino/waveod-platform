/* gp_fx_* do waveod sem áudio: os efeitos são os do catálogo, com as regras de board/gp150/fx.c. */
#include <string.h>
#include "../src/catalog.h"
#include "platform/flash.h"
#include "platform/safety.h"
#include "board/gp150/board.h"
#include "board/gp150/vfx.h"
#include "fw/bytes.h"
#include "ui/gp150/gp_app.h"

#include "board/gp150/suite.c"          /* aqui, para sim_restart zerar o que o reinício zera */

static int menu_of[GP_BLOCKS] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 }, model[GP_BLOCKS];
static float knobs[GP_BLOCKS][GP_KNOBS];
void safety_feed(void) { }
static uint8_t flash[VFX_END - GP_STORE_AT];    /* os presets e, depois, os efeitos instalados */
static int flash_ready;

const uint8_t *flash_ptr(uint32_t at, uint32_t n)
{
    if (!flash_ready)
        memset(flash, 0xff, sizeof flash), flash_ready = 1;
    return at < GP_STORE_AT || at - GP_STORE_AT + n > sizeof flash ? 0 : flash + (at - GP_STORE_AT);
}
int flash_erase_sector(uint32_t at) { memset((uint8_t *)flash_ptr(at, 1), 0xff, FLASH_SECTOR_SIZE); return 0; }
int flash_program(uint32_t at, const void *d, uint32_t n) { memcpy((uint8_t *)flash_ptr(at, n), d, n); return 0; }

/* os instalados, pela descrição que ela mesma dá (vfx_about) */
static struct cat_effect more[CAT_MENUS][VFX_SLOTS];
static const uint8_t *raw[CAT_MENUS][VFX_SLOTS];
static int nmore[CAT_MENUS];
static const struct cat_effect *at(int menu, int i)
{
    int n = cat_menus[menu].count;
    return i < n ? &cat_menus[menu].effects[i] : &more[menu][i - n];
}
void sim_restart(void)
{
    static struct cat_param params[VFX_SLOTS][CAT_KNOBS];
    memset(nmore, 0, sizeof nmore);
    for (int b = 0; b < GP_BLOCKS; b++)
        menu_of[b] = -1;
    restart = 0;
    vfx_init(1);
    for (int i = 0; i < vfx_count(); i++) {
        int menu;
        const uint8_t *e = vfx_entry(i, &menu);
        struct cat_effect *o = &more[menu][nmore[menu]];
        raw[menu][nmore[menu]++] = e;
        o->id = rd32(e + 0x34);
        o->name = (const char *)e + rd32(e + 0x38);
        o->type = (const char *)e + rd32(e + 0x3c);
        o->cost = (uint8_t)rd16(e + 0x44);
        o->nparams = (uint8_t)rd16(e + 0x46);
        o->params = params[i];
        const uint8_t *p = e + rd32(e + 0x48);
        for (int k = 0; k < o->nparams; k++, p += 24)
            params[i][k] = (struct cat_param){ (const char *)e + rd32(p), rdf32(p + 4), rdf32(p + 8), rdf32(p + 12), rdf32(p + 16), p[20], p[22] };
    }
}
const uint8_t *fx_entry(int menu, int index, int *count, int *installed)
{
#ifdef WAVEOD_OG                        /* como o waveod-arm64: três por menu, todos pela lista, com este nome de tipo */
    static uint8_t own[0x100];
    int some = cat_menus[menu].count < 3 ? cat_menus[menu].count : 3;
    *count = some;
    *installed = 1;
    if (index < 0 || index >= some)
        return 0;
    const struct cat_effect *o = &cat_menus[menu].effects[index];
    memset(own, 0, sizeof own);
    put32le(own + 0x34, o->id);
    put32le(own + 0x38, 0x60);
    put32le(own + 0x3c, 0x90);
    own[0x44] = o->cost;
    strncpy((char *)own + 0x60, o->name, 31);
    strcpy((char *)own + 0x90, "OpenGP150");
    return own;
#endif
    static uint8_t factory[0x100];      /* um de fábrica, sem parâmetros: quem pergunta só quer saber que é de fábrica */
    int n = cat_menus[menu].count;
    put32le(factory + 0x38, 0x60);
    put32le(factory + 0x3c, 0x60);
    *count = n + nmore[menu];
    *installed = index >= n;
    return index >= *count ? 0 : index < n ? factory : raw[menu][index - n];
}

static const struct cat_effect *of(int b) { return at(menu_of[b], model[b]); }
static void defaults(int b)
{
    memset(knobs[b], 0, sizeof knobs[b]);
    for (int k = 0; k < of(b)->nparams; k++)
        knobs[b][of(b)->params[k].knob] = of(b)->params[k].def;
}
int gp_fx_menu(int b) { return menu_of[b]; }
int gp_fx_models(int b) { return menu_of[b] < 0 ? 0 : cat_menus[menu_of[b]].count + nmore[menu_of[b]]; }
int gp_fx_assign(int b, int menu)
{
    if (menu == menu_of[b])
        return 0;
    menu_of[b] = menu;
    model[b] = 0;
    for (int i = 0; i < gp_fx_models(b); i++)
        if (at(menu, i)->id == (uint32_t[12]){ [2] = 0x03000000, [8] = 0x04000001, [9] = 0x0b000000, [10] = 0x0c000001 }[menu])
            model[b] = i;
    if (gp_fx_models(b))
        defaults(b);
    return 0;
}
const char *gp_fx_model_name(int b, int i) { return at(menu_of[b], i)->name; }
const char *gp_fx_model_type(int b, int i) { return at(menu_of[b], i)->type; }
int gp_fx_model_cost(int b, int i) { return at(menu_of[b], i)->cost; }
int gp_fx_model(int b) { return model[b]; }
uint32_t gp_fx_model_id(int b, int i) { return menu_of[b] == GP_MENU_CAB ? (uint32_t)i : at(menu_of[b], i)->id; }
uint32_t gp_fx_cab_id(int i) { return cat_menus[GP_MENU_CAB].effects[i].id; }
void gp_fx_load(int b, int i) { model[b] = i; defaults(b); }
const char *gp_fx_name(int b) { return gp_fx_models(b) ? of(b)->name : "-"; }
int gp_fx_cost(int b) { return gp_fx_models(b) ? of(b)->cost : 0; }
int gp_fx_params(int b) { return gp_fx_models(b) ? of(b)->nparams : 0; }
void gp_fx_param(int b, int k, struct gp_param *o)
{
    const struct cat_param *p = &of(b)->params[k];
    *o = (struct gp_param){ p->name, p->min, p->max, p->step, knobs[b][p->knob], p->sync >> 4 == 1 && knobs[b][p->sync & 15] >= 0.5f };
    if (o->synced)
        o->min = 0, o->max = 10, o->step = 1;
}
void gp_fx_set(int b, int k, float v) { knobs[b][of(b)->params[k].knob] = v; }
static int put(int b, int k, float v)
{
    struct gp_param p;
    gp_fx_param(b, k, &p);
    v = v < p.min ? p.min : v > p.max ? p.max : v;
    gp_fx_set(b, k, v);
    const struct cat_param *c = &of(b)->params[k];
    for (int i = 0; v != p.value && c->sync >> 4 == 2 && i < of(b)->nparams; i++) {
        const struct cat_param *s = &of(b)->params[i];
        if (s->sync >> 4 == 1 && (s->sync & 15) == c->knob)
            knobs[b][s->knob] = v >= 0.5f ? 4.0f : s->def;
    }
    return v != p.value;
}
int gp_fx_set_knob(int b, int knob, float v)
{
    for (int k = 0; k < gp_fx_params(b); k++)
        if (of(b)->params[k].knob == knob)
            return put(b, k, v);
    return 0;
}
int gp_fx_turn(int b, int k, int steps)
{
    struct gp_param p;
    gp_fx_param(b, k, &p);
    return put(b, k, p.value + (float)steps * p.step);
}
void gp_fx_knobs(int b, float o[GP_KNOBS]) { memcpy(o, knobs[b], sizeof knobs[b]); }
void gp_fx_set_knobs(int b, const float in[GP_KNOBS]) { memcpy(knobs[b], in, sizeof knobs[b]); }
void gp_fx_enable(int b, int on) { (void)b; (void)on; }
void gp_fx_order(const uint8_t *b, int n, const struct chain_prog *prog) { (void)b; (void)n; (void)prog; }
void gp_fx_mute(int on) { (void)on; }
void gp_fx_outputs(int m, int c) { (void)m; (void)c; }
void gp_fx_tempo(int bpm) { (void)bpm; }
