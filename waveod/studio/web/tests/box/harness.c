/*
 * The box's editor server as it is in the firmware (engine/gp150/box_msgs.c, editor/link.c and lzo.c, net/ws.c), with the
 * engine behind it replaced by a few stubs that remember what they were told: presets in memory (real records of fw/wv_preset.c),
 * the slots of the VFX. For studio/web's tests (tests/box.e2e.test.ts): harness PORT [ORIGIN]
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "engine/gp150/box_msgs.h"
#include "board/gp150/suite.h"
#include "engine/gp150/vfx.h"
#include "fw/wv_preset.h"
#include "fw/wv_store.h"
#include "net/ws.h"
#include "platform/time.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_presets.h"
#include "ui/gp150/gp_slots.h"

struct gp_state gp_state;
static uint8_t recs[PRESET_COUNT][WVP_MAX];
static int lens[PRESET_COUNT];
static struct preset tmp;
static struct { int used, len; uint8_t head[4]; } slots[VFX_SLOTS + 1];
static int reloads, reloads_seen;

/* no user IRs nor captures here */
const struct gp_slot *gp_slot(int i) { (void)i; return 0; }
const uint8_t *gp_slot_data(int i) { (void)i; return 0; }
int gp_slot_write(int i, const char name[16], const uint8_t *data, uint32_t len) { (void)i, (void)name, (void)data, (void)len; return -1; }

uint32_t time_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

void wvs_stats(struct wvs_stats *o) { o->sectors = 100; o->used = 7; o->free = 93; o->live_bytes = 1234; }

int gp_presets_origin(int n, int *pl)
{
    int stored = lens[n] > 0;
    if (pl)
        *pl = stored ? 0 : 2;
    return stored ? 0 : 2;
}

void gp_presets_name(int n, char o[PRESET_NAME_LEN + 1])
{
    if (lens[n] && !wvp_name(recs[n], (unsigned)lens[n], o))
        return;
    snprintf(o, PRESET_NAME_LEN + 1, "Empty %d", n + 1);
}

int gp_presets_read(int n, uint8_t *o, unsigned max)
{
    if (n < 0 || n >= PRESET_COUNT)
        return -1;
    if (!lens[n]) {
        preset_clear(&tmp, "Empty");
        return wvp_encode(&tmp, o, max);
    }
    if ((unsigned)lens[n] > max)
        return -1;
    memcpy(o, recs[n], (size_t)lens[n]);
    return lens[n];
}

int gp_presets_edited(uint8_t *o, unsigned max)
{
    char nm[PRESET_NAME_LEN + 1];
    gp_presets_name(gp_state.preset, nm);
    preset_clear(&tmp, nm);
    gp_state.changed = 1;
    return wvp_encode(&tmp, o, max);
}

int gp_presets_store(int n, const uint8_t *b, int len)
{
    if (len < 4 || len > WVP_MAX || wvp_decode(b, (unsigned)len, &tmp))
        return GP_STORE_BAD_RECORD;
    memcpy(recs[n], b, (size_t)len);
    lens[n] = len;
    return GP_STORED;
}

/* The chain the engine would hold: 12 blocks, each of a menu with models (the menus 2 and 9 have two, "Fuzz" / "Dirt" and "Echo" / "Tape",
   the others one), in 12 places. Started as it was: block 2 (Fuzz) and 7 (Echo). Knobs of a model: Fuzz 2 at positions 1 and 3, the others one at 0 */
static int menu_of[GP_BLOCKS] = { -1, -1, 2, -1, -1, -1, -1, 9, -1, -1, -1, -1 }, model_of[GP_BLOCKS];
static float knob_of[GP_BLOCKS][GP_KNOBS] = { [2] = { 0, 50, 0, 0 }, [7] = { 300 } };
static int by_block;
static struct gp_route_view route_of;
static char pname[PRESET_NAME_LEN + 1] = "Harness";
static const char *const names[12][2] = { { "Comp" }, { "Wah" }, { "Fuzz", "Dirt" }, { "Gate" }, { "Amp" }, { "NR" }, { "Cab" }, { "EQ" },
                                          { "Chorus" }, { "Echo", "Tape" }, { "Hall" }, { "Vol" } };

int gp_fx_models(int b) { return menu_of[b] < 0 ? 0 : menu_of[b] == 2 || menu_of[b] == 9 ? 2 : 1; }
int gp_fx_menu(int b) { return menu_of[b]; }
int gp_fx_model(int b) { return model_of[b]; }
const char *gp_fx_name(int b) { return names[menu_of[b]][model_of[b]]; }
const char *gp_fx_model_type(int b, int i) { (void)b, (void)i; return "Type"; }
uint32_t gp_fx_model_id(int b, int i) { return 0x2000u + (uint32_t)menu_of[b] * 16 + (uint32_t)i; }
uint32_t gp_fx_cab_id(int i) { return 0x3000u + (uint32_t)i; }
int gp_fx_items(int menu) { return menu < 0 || menu >= 12 ? 0 : menu == 2 || menu == 9 ? 2 : 1; }
int gp_fx_item(int menu, int i, struct gp_item *o)
{
    if (i < 0 || i >= gp_fx_items(menu))
        return 0;
    *o = (struct gp_item){ .name = names[menu][i], .type = "Type", .id = 0x2000u + (uint32_t)menu * 16 + (uint32_t)i, .cost = 10 + menu };
    o->n = menu == 2 ? 2 : 1;
    o->param[0] = (typeof(o->param[0])){ menu == 2 ? "Gain" : "Time", menu == 2 ? 0 : 20, menu == 2 ? 100 : 1000, menu == 2 ? 1 : 10, menu == 2 ? 50 : 300, 0, 0 };
    o->param[1] = (typeof(o->param[0])){ "Level", -12, 12, 0.5f, 0, 1, 0x10 };
    return 1;
}
void gp_fx_knobs(int b, float o[GP_KNOBS]) { memcpy(o, knob_of[b], sizeof knob_of[b]); }
/* a model looked at, not loaded: the menus 2 and 9 have one each, whatever the id */
int gp_fx_peek(int menu, int index, uint32_t id, struct gp_peek *o)
{
    (void)index, (void)id;
    if (menu != 2 && menu != 9)
        return 0;
    o->name = menu == 2 ? "Fuzz" : "Echo";
    o->n = menu == 2 ? 2 : 1;
    for (int k = 0; k < o->n; k++) {
        gp_fx_param(menu == 2 ? 2 : 7, k, &o->param[k]);
        o->knob[k] = gp_fx_param_knob(menu == 2 ? 2 : 7, k);
    }
    return 1;
}
int gp_fx_params(int b) { return menu_of[b] == 2 ? 2 : 1; }
int gp_fx_param_knob(int b, int k) { return menu_of[b] == 2 ? 1 + 2 * k : 0; }
void gp_fx_param(int b, int k, struct gp_param *o)
{
    static const struct gp_param f[2] = { { "Gain", 0, 100, 1, 50, 0 }, { "Level", -12, 12, 0.5f, 0, 0 } };
    static const struct gp_param e = { "Time", 20, 1000, 10, 300, 0 };
    *o = menu_of[b] == 2 ? f[k] : e;
    o->value = knob_of[b][gp_fx_param_knob(b, k)];
}

int gp_app_place(int b)
{
    for (int i = 0; i < GP_PLACES; i++)
        if (gp_state.chain[i] == b)
            return i;
    return -1;
}
void gp_app_remote_blocks(int on) { by_block = on; }
void gp_app_route(struct gp_route_view *v)
{
    *v = route_of;
    for (int b = 0; b < GP_BLOCKS; b++) {
        v->cell[b] = gp_app_place(b) < 0 ? 0xff : (uint8_t)gp_app_place(b);
        v->menu[b] = gp_app_place(b) < 0 ? 0xff : (uint8_t)menu_of[b];
    }
}
void gp_app_remote_route(const struct gp_route_view *v)
{
    int32_t next[GP_PLACES];
    for (int i = 0; i < GP_PLACES; i++)
        next[i] = -1;
    for (int b = 0; b < GP_BLOCKS; b++) {
        if (gp_app_place(b) < 0)
            continue;
        if (v->cell[b] >= GP_PLACES) {
            menu_of[b] = -1;
            continue;
        }
        if (next[v->cell[b]] >= 0)
            return;
        next[v->cell[b]] = b;
    }
    memcpy(gp_state.chain, next, sizeof next);
    route_of.mode = v->mode, route_of.split = v->split, route_of.merge = v->merge;
    memcpy(route_of.joint, v->joint, sizeof route_of.joint);
    gp_state.route_mode = v->mode, gp_state.split = v->split, gp_state.merge = v->merge;
    for (int k = 0; k < 6; k++)
        gp_state.joint[k] = v->joint[k];
    gp_state.changed = 1;
}
int gp_app_path(uint8_t o[GP_BLOCKS])
{
    int n = 0;
    for (int i = 0; i < GP_PLACES; i++)
        if (gp_state.chain[i] >= 0)
            o[n++] = (uint8_t)gp_state.chain[i];
    return n;
}
void gp_app_remote_on(int b, int on) { if (gp_app_place(b) >= 0) { gp_state.on[b] = on != 0; gp_state.changed = 1; } }
void gp_app_remote_knob(int b, uint32_t id, int knob, float v)
{
    if (gp_app_place(b) >= 0 && id == gp_fx_model_id(b, model_of[b])) { knob_of[b][knob] = v; gp_state.changed = 1; }
}
void gp_app_remote_model(int b, uint32_t id)
{
    for (int i = 0; i < gp_fx_models(b); i++)
        if (gp_fx_model_id(b, i) == id && i != model_of[b]) {
            model_of[b] = i;
            memset(knob_of[b], 0, sizeof knob_of[b]);
            gp_state.changed = 1;
        }
}
void gp_app_remote_add(int b, int menu, int cell, uint32_t id)
{
    if (gp_app_place(b) >= 0 || gp_state.chain[cell] >= 0)
        return;
    for (int i = 0; i < gp_fx_items(menu); i++) {
        struct gp_item it;
        if (gp_fx_item(menu, i, &it) && it.id == id) {
            menu_of[b] = menu, model_of[b] = i;
            memset(knob_of[b], 0, sizeof knob_of[b]);
            gp_state.chain[cell] = b;
            gp_state.on[b] = 1;
            gp_state.changed = 1;
        }
    }
}
const char *gp_app_preset_name(void) { return pname; }
int gp_app_remote_save(int n, const char *name)
{
    snprintf(pname, sizeof pname, "%s", name);
    gp_state.preset = n;
    gp_state.changed = 0;
    return 0;
}

int gp_presets_erase(int n) { lens[n] = 0; return 0; }
void gp_app_remote_preset(int n) { gp_state.preset = n; gp_state.changed = 0; }
void gp_app_remote_scene(int n) { gp_state.scene = n; }
void gp_app_remote_bpm(int bpm) { gp_state.bpm = bpm; }
void gp_app_remote_reload(void) { gp_state.changed = 0; }

int vfx_write(int slot, const uint8_t *c, int len)
{
    if (len < 4)
        return VFX_FORMAT;
    if (c[0] == 0xEE)                   /* a container the harness refuses */
        return VFX_CRC;
    slots[slot].used = 1;
    slots[slot].len = len;
    memcpy(slots[slot].head, c, 4);
    return VFX_STORED;
}

void vfx_info(uint8_t o[VFX_INFO])
{
    memset(o, 0, VFX_INFO);
    o[0] = 1;
    o[2] = 1;
    memcpy(o + 4, "gp150", 5);
    o[20] = VFX_SLOTS;
    o[22] = VFX_PARTS;
    for (int s = 1; s <= VFX_SLOTS; s++) {
        uint8_t *e = o + 24 + 40 * (s - 1);
        e[0] = (uint8_t)s;
        e[2] = slots[s].used ? 0 : 1;
        e[4] = VFX_ROOM & 255;
        e[5] = VFX_ROOM >> 8;
        if (slots[s].used) {
            memcpy(e + 8, slots[s].head, 4);
            e[12] = (uint8_t)(s % VFX_BLOCKS);
            snprintf((char *)e + 16, 23, "Effect %d", s);
        }
    }
}

/* one effect: "Fuzz" (type "DST") with two knobs; `count` says how many times the list was read again */
int vfx_describe(uint8_t *p, uint32_t block, uint32_t index)
{
    memset(p, 0, 8 + VFX_ABOUT);
    p[0] = (uint8_t)block;
    p[1] = 3;
    p[2] = (uint8_t)index;
    p[4] = (uint8_t)(10 + reloads_seen);
    uint8_t *e = p + 8;
    memcpy(e, "\x11\x22\x33\x44", 4);
    e[4] = (uint8_t)block;
    e[5] = 12;
    e[6] = 2;
    uint8_t *o = e + 8;
    o += sprintf((char *)o, "Fuzz") + 1;
    o += sprintf((char *)o, "DST") + 1;
    static const float knob[2][4] = { { 0, 100, 1, 50 }, { -12, 12, 0.5f, 0 } };
    for (int k = 0; k < 2; k++) {
        o += sprintf((char *)o, k ? "Level" : "Gain") + 1;
        memcpy(o, knob[k], 16);
        o[16] = (uint8_t)k;
        o[17] = k ? 2 : 1;
        o[18] = k ? 2 : 0;
        o[19] = 0xff;
        o += 22;
    }
    return (int)(o - p);
}

static volatile int quit;
static void stop(int s) { (void)s; quit = 1; }

int main(int argc, char **argv)
{
    setvbuf(stdout, 0, _IOLBF, 0);
    if (argc < 2 || ws_open("127.0.0.1", atoi(argv[1]), argc > 2 ? argv[2] : 0))
        return 1;
    signal(SIGTERM, stop);
    signal(SIGINT, stop);
    box_msgs_init();
    for (int i = 0; i < GP_PLACES; i++)
        gp_state.chain[i] = -1;
    gp_state.chain[0] = 7;                  /* the order of the chain is the place's: Echo first, then Fuzz */
    gp_state.chain[1] = 2;
    while (!quit) {
        uint32_t now = time_ms();
        uint8_t b[512];
        int n;
        ws_poll(now);
        while ((n = ws_read(b, sizeof b)) > 0)
            box_msgs_feed(b, n);
        box_msgs_poll();
        ws_poll(now);
        if (box_msgs_reload()) {
            reloads_seen++;
            reloads++;
            box_msgs_reloaded();
        }
        struct timespec d = { 0, 1000000 };
        nanosleep(&d, 0);
    }
    return 0;
}
