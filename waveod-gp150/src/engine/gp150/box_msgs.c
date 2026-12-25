/* see box_msgs.h */
#include "engine/gp150/box_msgs.h"
#include <string.h>
#include "engine/gp150/fx.h"
#include "engine/gp150/vfx.h"
#include "editor/link.h"
#include "editor/lzo.h"
#include "fw/preset_format.h"
#include "fw/wv_preset.h"
#include "fw/wv_store.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_presets.h"
#ifndef WAVEOD_LINUX                    /* wavebox has its own IRs and captures (platform/linux) */
#include "fw/crc32.h"
#include "nam/capture.h"
#include "ui/gp150/gp_slots.h"
#endif
#ifndef WAVEOD_LINUX                    /* wavebox has its own IRs and captures (platform/linux) */
#include "fw/crc32.h"
#include "nam/capture.h"
#include "ui/gp150/gp_slots.h"
#endif

#if __has_include("waveod_version.h")
#include "waveod_version.h"
#endif
#ifndef WAVEOD_VERSION
#define WAVEOD_VERSION "dev"
#endif

#define WORK_MAX 0x2400                 /* a container (7980 bytes) with its words, a list (240 x 19 + 4) */
#define EDITED   0xFFFFu                /* get: the preset in play (wv_msgs.c WV_EDITED) */
#define E_INDEX  (-10)                  /* presets.h's */
#define E_ENCODE (-12)
#define E_ARGS   (-21)
#define E_FLASH  (-23)

#define CMD_WV_INFO  0x1F000001u
#define CMD_WV_LIST  0x1F000002u
#define CMD_WV_GET   0x1F000003u
#define CMD_WV_PUT   0x1F000004u
#define CMD_WV_LOAD  0x1F000005u
#define CMD_WV_MOVE  0x1F000006u
#define CMD_WV_COPY  0x1F000007u
#define CMD_WV_DESCRIBE 0x1F000008u
#define CMD_WV_ERASE 0x1F000029u
#define CMD_WV_RIG     0x1F000015u
#define CMD_WV_BLOCK   0x1F000016u
#define CMD_WV_CATALOG 0x1F000017u
#define CMD_WV_EDIT    0x1F000018u

static uint8_t in[WORK_MAX], out[WORK_MAX];
static int reload, slots_changed;

static void w16(unsigned at, uint32_t v)
{
    out[at] = (uint8_t)v;
    out[at + 1] = (uint8_t)(v >> 8);
}

static void w32(unsigned at, uint32_t v)
{
    w16(at, v & 0xffff);
    w16(at + 2, v >> 16);
}

static uint32_t r32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* two words and an error: the answer of a request that changes something */
static void answer(uint32_t cmd, uint32_t a, int err)
{
    w32(0, a);
    w32(4, (uint32_t)err);
    link_send(cmd, out, 8);
}

static void info(uint32_t cmd)
{
    struct wvs_stats s;
    wvs_stats(&s);
    memset(out, 0, 52);
    memcpy(out, "WVOD", 4);
    w16(4, BOX_PROTOCOL);
    w16(6, PRESET_COUNT);
    w16(8, (uint32_t)gp_state.preset);
    out[10] = (uint8_t)(gp_state.changed != 0);
    out[11] = 1;                        /* the GP-150's engine */
    w32(12, s.sectors);
    w32(16, s.used);
    w32(20, s.free);
    w32(24, s.live_bytes);
    strncpy((char *)out + 28, WAVEOD_VERSION, 23);
    link_send(cmd, out, 52);
}

static void list(uint32_t cmd)
{
    w16(0, PRESET_COUNT);
    w16(2, (uint32_t)gp_state.preset);
    for (int i = 0; i < PRESET_COUNT; i++) {
        uint8_t *e = out + 4 + 19 * i;
        char name[PRESET_NAME_LEN + 1];
        int place;
        e[0] = (uint8_t)gp_presets_origin(i, &place);
        e[1] = (uint8_t)place;
        gp_presets_name(i, name);
        memset(e + 2, 0, PRESET_NAME_LEN);
        memcpy(e + 2, name, strlen(name));
    }
    link_send(cmd, out, 4 + 19 * PRESET_COUNT);
}

static void get(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    uint32_t index = n >= 4 ? r32(p) : ~0u;
    int origin = -1, len = 0;
    if (index == EDITED) {
        len = gp_presets_edited(out + 12, WORK_MAX - 12);
        origin = len < 0 ? -1 : gp_presets_origin(gp_state.preset, 0);
    } else if (index < PRESET_COUNT) {
        len = gp_presets_read((int)index, out + 12, WORK_MAX - 12);
        origin = len < 0 ? -1 : gp_presets_origin((int)index, 0);
    }
    if (len < 0 || origin < 0) {
        origin = -1;
        len = 0;
    }
    w32(0, index);
    w32(4, (uint32_t)origin);
    w32(8, (uint32_t)len);
    link_send(cmd, out, 12 + (uint32_t)len);
}

/* a record into a place: 0, or the errors of presets.h */
static int store(int n, const uint8_t *rec, int len)
{
    switch (gp_presets_store(n, rec, len)) {
    case GP_STORED: return 0;
    case GP_STORE_BAD_RECORD: return E_ENCODE;
    default: return E_FLASH;
    }
}

static int erase_place(int n)
{
    return gp_presets_erase(n) ? E_FLASH : 0;
}

static void put(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    uint32_t index = n >= 8 ? r32(p) : ~0u, len = n >= 8 ? r32(p + 4) : 0;
    int err = E_INDEX;
    if (index < PRESET_COUNT && len <= n - 8) {
        err = store((int)index, p + 8, (int)len);
        if (!err && (int)index == gp_state.preset)
            gp_app_remote_reload();
    }
    answer(cmd, index, err);
}

static void load(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    uint32_t index = n >= 4 ? r32(p) : ~0u;
    int err = E_INDEX;
    if (index < PRESET_COUNT) {
        gp_app_remote_preset((int)index);
        err = 0;
    }
    answer(cmd, index, err);
}

/* what place `from` holds goes to `to`: its record, or nothing when the place is empty (an empty place stays empty) */
static int put_from(int to, const uint8_t *rec, int len, int origin)
{
    return origin == 2 ? erase_place(to) : store(to, rec, len);
}

static void answer3(uint32_t cmd, uint32_t a, uint32_t b, int err)
{
    w32(0, a);
    w32(4, b);
    w32(8, (uint32_t)err);
    link_send(cmd, out, 12);
}

/* the preset `from` goes to `to` and the ones between shift by one place, as the editor's move */
static void move_msg(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    static uint8_t held[WVP_MAX], rec[WVP_MAX];
    int from = n >= 8 ? (int)r32(p) : -1, to = n >= 8 ? (int)r32(p + 4) : -1, err = E_INDEX;
    if (from >= 0 && from < PRESET_COUNT && to >= 0 && to < PRESET_COUNT) {
        err = 0;
        int origin = gp_presets_origin(from, 0), len = gp_presets_read(from, held, sizeof held);
        if (len < 0)
            err = E_ENCODE;
        for (int i = from, step = from < to ? 1 : -1; !err && i != to; i += step) {
            int o = gp_presets_origin(i + step, 0), m = gp_presets_read(i + step, rec, sizeof rec);
            err = m < 0 ? E_ENCODE : put_from(i, rec, m, o);
        }
        if (!err)
            err = put_from(to, held, len, origin);
        if (!err) {                         /* the active preset keeps being the same preset: its edits go with it */
            int cur = gp_state.preset;
            if (cur == from)
                cur = to;
            else if (from < cur && cur <= to)
                cur--;
            else if (to <= cur && cur < from)
                cur++;
            gp_state.preset = cur;
        }
    }
    answer3(cmd, (uint32_t)from, (uint32_t)to, err);
}

/* preset `from` over `to`; the one in play with its edits, like the editor's copy */
static void copy_msg(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    static uint8_t rec[WVP_MAX];
    int from = n >= 8 ? (int)r32(p) : -1, to = n >= 8 ? (int)r32(p + 4) : -1, err = E_INDEX;
    if (from >= 0 && from < PRESET_COUNT && to >= 0 && to < PRESET_COUNT) {
        int edited = from == gp_state.preset && gp_state.changed;
        int len = edited ? gp_presets_edited(rec, sizeof rec) : gp_presets_read(from, rec, sizeof rec);
        err = len < 0 ? E_ENCODE : store(to, rec, len);
        if (!err && to == gp_state.preset)
            gp_app_remote_reload();
    }
    answer3(cmd, (uint32_t)from, (uint32_t)to, err);
}

/* nothing stored there from now on (the first places show the factory's again); the one in play is read again */
static void erase_msg(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    uint32_t index = n >= 4 ? r32(p) : ~0u;
    int err = E_INDEX;
    if (index < PRESET_COUNT) {
        err = erase_place((int)index);
        if (!err && (int)index == gp_state.preset)
            gp_app_remote_reload();
    }
    answer(cmd, index, err);
}

static unsigned text(unsigned at, const char *s)
{
    unsigned n = s ? (unsigned)strlen(s) : 0;
    if (n > 255)
        n = 255;
    out[at] = (uint8_t)n;
    memcpy(out + at + 1, s, n);
    return at + 1 + n;
}

static unsigned wf32(unsigned at, float v)
{
    uint32_t u;
    memcpy(&u, &v, 4);
    w32(at, u);
    return at + 4;
}

/* one block of describe: its place, menu, name and the parameters with their ranges; the new end */
static unsigned put_block(unsigned at, int b, int menu, const struct gp_peek *pk)
{
    out[at] = (uint8_t)b;
    out[at + 1] = (uint8_t)menu;
    at = text(at + 2, pk->name);
    out[at++] = (uint8_t)pk->n;
    for (int k = 0; k < pk->n; k++) {
        out[at] = (uint8_t)pk->knob[k];
        at = text(at + 1, pk->param[k].name);
        at = wf32(at, pk->param[k].min);
        at = wf32(at, pk->param[k].max);
        at = wf32(at, pk->param[k].step);
    }
    return at;
}

/* the preset's control table, and its blocks with the names and ranges of their parameters (for the one in play, the effects
   loaded; for a stored one, the library's, looked at without loading) */
static void describe(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    static struct preset pre;
    static uint8_t rec[WVP_MAX];
    uint32_t index = n >= 4 ? r32(p) : ~0u;
    int playing = index == EDITED || (index < PRESET_COUNT && (int)index == gp_state.preset);
    int len = -1;
    if (playing)
        len = gp_presets_edited(rec, sizeof rec);
    else if (index < PRESET_COUNT)
        len = gp_presets_read((int)index, rec, sizeof rec);
    if (len < 0 || wvp_decode(rec, (unsigned)len, &pre)) {
        w32(0, index);
        w32(4, (uint32_t)-1);
        link_send(cmd, out, 8);
        return;
    }
    w32(0, index);
    w32(4, (uint32_t)gp_presets_origin(playing ? gp_state.preset : (int)index, 0));
    int cn = wvp_encode_controls(&pre.controls, out + 8, WORK_MAX / 2);
    unsigned at = 8 + (unsigned)(cn < 0 ? 0 : cn), count_at = at++;
    out[count_at] = 0;
    for (int place = 0; playing && place < GP_PLACES; place++) {
        int b = gp_state.chain[place];
        if (b < 0 || !gp_fx_models(b) || at + 2 + 24 + 1 + GP_KNOBS * (2 + 24 + 12) > WORK_MAX)
            continue;
        struct gp_peek pk = { .name = gp_fx_name(b) };
        for (int k = 0; k < gp_fx_params(b) && k < GP_KNOBS; k++) {
            int knob = gp_fx_param_knob(b, k);
            if (knob < 0)
                continue;
            pk.knob[pk.n] = knob;
            gp_fx_param(b, k, &pk.param[pk.n++]);
        }
        at = put_block(at, b, gp_fx_menu(b), &pk);
        out[count_at]++;
    }
    /* a stored preset's: the effects are not loaded, so each is looked at in the library by its id */
    for (int i = 0; !playing && i < pre.count; i++) {
        int b = pre.order[i];
        const struct preset_slot *s = b >= 0 && b < GP_BLOCKS ? &pre.slot[b] : 0;
        struct gp_peek pk;
        if (!s || s->menu < 0 || at + 2 + 24 + 1 + GP_KNOBS * (2 + 24 + 12) > WORK_MAX || !gp_fx_peek(s->menu, s->index, s->id, &pk))
            continue;
        at = put_block(at, b, s->menu, &pk);
        out[count_at]++;
    }
    link_send(cmd, out, at);
}


/* ---- the live chain: rig / block / catalog / edit (editor/wv_rig_msgs.c) on the GP engine ---------------------------
   A slot is one of the engine's 12 blocks, a cell one of its 12 places, a menu one of its 12 kinds; an item of a catalog
   menu is a model of it. What the GP-150 has not (scene names, lanes, the volume of the preset) is told as nothing. */

enum { KIND_LIBRARY };
enum { OP_PARAM, OP_ON, OP_PLACE, OP_MOVE, OP_REMOVE, OP_REPLACE, OP_ROUTE, OP_JOINT, OP_SCENE, OP_VOLUME,
       OP_BPM, OP_SAVE, OP_SCENE_PICK, OP_NAME = 17, OP_INSERT = 18 };
#define E_EDIT (-21)

static struct {
    int32_t preset, scene, changed, route[3 + JOINT_PARAMS], on[GP_BLOCKS], chain[GP_PLACES], model[GP_BLOCKS];
    float knob[GP_BLOCKS][GP_KNOBS];
} last;
static uint32_t gen, loads;
static char save_name[PRESET_NAME_LEN + 1];
static int named;

/* gen moves when anything the chain screen shows has changed, whoever changed it */
static void track(void)
{
    static int started;
    typeof(last) cur;
    memset(&cur, 0, sizeof cur);
    cur.preset = gp_state.preset;
    cur.scene = gp_state.scene;
    cur.changed = gp_state.changed != 0;
    cur.route[0] = gp_state.route_mode;
    cur.route[1] = gp_state.split;
    cur.route[2] = gp_state.merge;
    for (int k = 0; k < JOINT_PARAMS; k++)
        cur.route[3 + k] = gp_state.joint[k];
    for (int i = 0; i < GP_PLACES; i++)
        cur.chain[i] = gp_state.chain[i];
    for (int b = 0; b < GP_BLOCKS; b++) {
        cur.on[b] = gp_state.on[b];
        if (gp_app_place(b) < 0) {
            cur.model[b] = -1;
            continue;
        }
        cur.model[b] = gp_fx_model(b);
        gp_fx_knobs(b, cur.knob[b]);
    }
    if (started && cur.preset != last.preset)
        loads++;
    if (!started || memcmp(&cur, &last, sizeof cur))
        gen++;
    started = 1;
    last = cur;
}

static uint32_t item_id(int b)
{
    return gp_fx_menu(b) == GP_MENU_CAB ? gp_fx_cab_id(gp_fx_model(b)) : gp_fx_model_id(b, gp_fx_model(b));
}

/* The GP-150 has no volume of the preset: the editor's VOL is the Volume of the VOL block, saved with the preset.
   The first one in the chain, -1 = none. */
#define VOL_MENU (GP_MENUS - 1)
static int vol_block(void)
{
    for (int b = 0; b < GP_BLOCKS; b++)
        if (gp_app_place(b) >= 0 && gp_fx_models(b) && gp_fx_menu(b) == VOL_MENU)
            return b;
    return -1;
}

static uint8_t vol_value(void)
{
    float knob[GP_KNOBS];
    int b = vol_block();
    if (b < 0)
        return 100;
    gp_fx_knobs(b, knob);
    float v = knob[gp_fx_param_knob(b, 0)];
    return (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v + 0.5f);
}

static void rig_msg(uint32_t cmd)
{
    gp_app_remote_blocks(1);
    track();
    struct gp_route_view v;
    uint8_t path[GP_BLOCKS];
    int count = gp_app_path(path), used = 0;
    gp_app_route(&v);
    unsigned at = 0;
    w32(at, gen), w32(at + 4, loads), w16(at + 8, (uint32_t)gp_state.preset);
    out[at + 10] = (uint8_t)(gp_state.changed != 0);
    out[at + 11] = vol_value();
    w16(at + 12, (uint32_t)gp_state.bpm);
    out[at + 14] = v.mode, out[at + 15] = v.split, out[at + 16] = v.merge;
    for (int k = 0; k < JOINT_PARAMS; k++)
        out[at + 17 + k] = v.joint[k];
    at += 17 + JOINT_PARAMS;
    out[at++] = (uint8_t)gp_state.scene;
    out[at++] = 1;                      /* edits go to the scene that plays */
    at = text(at, gp_app_preset_name());
    for (int n = 0; n < 4; n++)
        at = text(at, "");
    out[at++] = (uint8_t)count;
    for (int i = 0; i < count; i++)
        out[at++] = path[i];
    unsigned count_at = at++;
    for (int b = 0; b < GP_BLOCKS && at + 64 + 2 * 24 < WORK_MAX; b++) {
        if (gp_app_place(b) < 0 || !gp_fx_models(b))
            continue;
        out[at++] = (uint8_t)b;
        out[at++] = (uint8_t)(gp_state.on[b] != 0);
        out[at++] = (uint8_t)gp_fx_menu(b);
        w16(at, (uint32_t)gp_fx_model(b));
        w32(at + 2, item_id(b));
        at += 6;
        out[at++] = (uint8_t)gp_app_place(b);
        out[at++] = KIND_LIBRARY;
        out[at++] = (uint8_t)gp_fx_params(b);
        at = text(at, gp_fx_name(b));
        at = text(at, gp_fx_model_type(b, gp_fx_model(b)));
        used++;
    }
    out[count_at] = (uint8_t)used;
    out[at++] = 2;                      /* the preset's tempo, the global one: none */
    w16(at, (uint32_t)gp_state.bpm), w16(at + 2, 0);
    at += 4;
    link_send(cmd, out, at);
}

/* a value as the editor shows it: whole, or with two decimals (no printf: the pedal has no C library for it) */
static unsigned value_text(unsigned at, float v)
{
    char s[24], *p = s + sizeof s;
    int whole = v == (float)(int)v;
    float scaled = (v < 0 ? -v : v) * (whole ? 1.0f : 100.0f);
    uint32_t n = scaled < 4e9f ? (uint32_t)(scaled + 0.5f) : 0;
    *--p = 0;
    for (int digit = 0; n || digit < (whole ? 1 : 3); digit++) {
        if (!whole && digit == 2)
            *--p = '.';
        *--p = (char)('0' + n % 10u);
        n /= 10u;
    }
    if (v < 0)
        *--p = '-';
    return text(at, p);
}

static void block_msg(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    int b = n >= 4 ? (int)r32(p) : -1;
    w32(0, (uint32_t)b);
    if (b < 0 || b >= GP_BLOCKS || gp_app_place(b) < 0 || !gp_fx_models(b)) {
        w32(4, (uint32_t)E_INDEX);
        link_send(cmd, out, 8);
        return;
    }
    w32(4, 0);
    unsigned at = 9, count = 0;
    for (int k = 0; k < gp_fx_params(b) && at + 120 < WORK_MAX; k++) {
        struct gp_param q;
        gp_fx_param(b, k, &q);
        out[at++] = (uint8_t)gp_fx_param_knob(b, k);
        out[at++] = (uint8_t)(q.synced ? 1 : 0);
        at = wf32(at, q.min);
        at = wf32(at, q.max);
        at = wf32(at, q.step);
        at = wf32(at, q.min);           /* the default is not told by the engine */
        at = wf32(at, q.value);
        at = text(at, q.name);
        at = value_text(at, q.value);
        out[at++] = 0;
        count++;
    }
    out[8] = (uint8_t)count;
    link_send(cmd, out, at);
}

#define CATALOG_PAGE 3000               /* bytes of a catalog answer: a small client holds one at a time */

/* The reply: the items (as wv_rig_msgs.c), then, for the ones above in the same order, what the GP-150's panel needs before an effect
   is in the chain (an older reader stops at the items): u8 1, per item {u8 cost, u8 parameters, per parameter {u8 knob, u8 sync,
   f32 min, max, step, default, text name}} */
static void catalog_msg(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    static struct gp_item it[40];
    int menu = n >= 8 ? (int)r32(p) : -1, first = n >= 8 ? (int)r32(p + 4) : 0, count = gp_fx_items(menu);
    w32(0, (uint32_t)menu), w32(4, (uint32_t)count), w32(8, (uint32_t)first);
    unsigned at = 13, items = 0, extra = 0;
    for (int k = first < 0 ? 0 : first; k < count && items < 40; k++) {
        struct gp_item *x = &it[items];
        if (!gp_fx_item(menu, k, x))
            continue;
        unsigned own = 7 + 2 + (unsigned)strlen(x->name) + (unsigned)strlen(x->type), more = 2;
        for (int j = 0; j < x->n; j++)
            more += 18 + 1 + (unsigned)strlen(x->param[j].name);
        if (items && at + own + extra + more + 1 > CATALOG_PAGE)
            break;
        w16(at, (uint32_t)k);
        w32(at + 2, x->id);
        out[at + 6] = KIND_LIBRARY;
        at = text(at + 7, x->name);
        at = text(at, x->type);
        extra += more;
        items++;
    }
    out[12] = (uint8_t)items;
    out[at++] = 1;
    for (unsigned i = 0; i < items; i++) {
        out[at++] = (uint8_t)it[i].cost;
        out[at++] = (uint8_t)it[i].n;
        for (int j = 0; j < it[i].n; j++) {
            out[at++] = it[i].param[j].knob;
            out[at++] = it[i].param[j].sync;
            at = wf32(at, it[i].param[j].min);
            at = wf32(at, it[i].param[j].max);
            at = wf32(at, it[i].param[j].step);
            at = wf32(at, it[i].param[j].def);
            at = text(at, it[i].param[j].name);
        }
    }
    link_send(cmd, out, at);
}

static int free_block(void)
{
    for (int b = 0; b < GP_BLOCKS; b++)
        if (gp_app_place(b) < 0)
            return b;
    return -1;
}

/* a block into an empty cell, with model `item` of `menu`: its slot, or an error */
static int place(int cell, int menu, int item)
{
    struct gp_item it;
    int b = free_block();
    if (cell < 0 || cell >= GP_PLACES || b < 0 || !gp_fx_item(menu, item, &it))
        return E_EDIT;
    gp_app_remote_add(b, menu, cell, it.id);
    return gp_app_place(b) == cell ? b : E_EDIT;
}

static int cell_block(const struct gp_route_view *v, int cell)
{
    for (int b = 0; b < GP_BLOCKS; b++)
        if (v->cell[b] == cell)
            return b;
    return -1;
}

static int routed_change(const struct gp_route_view *v)
{
    gp_app_remote_route(v);
    return 0;
}

/* the blocks of lane `lane` (cells lane * 6 ..) with `slot` at position `at`, the others keeping their order */
static int insert(int slot, int lane, int at)
{
    struct gp_route_view v;
    int order[6], n = 0;
    if (slot >= GP_BLOCKS || gp_app_place(slot) < 0 || lane < 0 || lane > 1)
        return E_EDIT;
    gp_app_route(&v);
    for (int c = 0; c < 6; c++) {
        int b = cell_block(&v, lane * 6 + c);
        if (b >= 0 && b != slot)
            order[n++] = b;
    }
    at = at < 0 ? 0 : at > n ? n : at;
    if (n >= 6)
        return -1;
    for (int i = n; i > at; i--)
        order[i] = order[i - 1];
    order[at] = slot;
    n++;
    v.cell[slot] = 0xff;
    for (int i = 0; i < n; i++)
        v.cell[order[i]] = (uint8_t)(lane * 6 + i);
    return routed_change(&v);
}

static void edit_msg(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    uint32_t op = n >= 20 ? r32(p) : ~0u;
    int a = n >= 20 ? (int)r32(p + 4) : 0, b = n >= 20 ? (int)r32(p + 8) : 0, c = n >= 20 ? (int)r32(p + 12) : 0, res = E_EDIT;
    float v = 0;
    struct gp_route_view rv;
    if (n >= 20) {
        uint32_t u = r32(p + 16);
        memcpy(&v, &u, 4);
    }
    gp_app_remote_blocks(1);
    gp_app_route(&rv);
    int slot_ok = a >= 0 && a < GP_BLOCKS && gp_app_place(a) >= 0 && gp_fx_models(a);
    switch (op) {
    case OP_PARAM:
        if (slot_ok && b >= 0 && b < gp_fx_params(a) && v > -1e6f && v < 1e6f) {
            gp_app_remote_knob(a, item_id(a), gp_fx_param_knob(a, b), v);
            res = 0;
        }
        break;
    case OP_SCENE:
    case OP_SCENE_PICK:
        if (a >= 0 && a < GP_SCENES) {
            gp_app_remote_scene(a);
            res = 0;
        }
        break;
    case OP_BPM:
        gp_app_remote_bpm(a);
        res = 0;
        break;
    case OP_VOLUME: {
        int vol = vol_block();
        if (vol >= 0) {
            gp_app_remote_knob(vol, item_id(vol), gp_fx_param_knob(vol, 0), (float)(a < 0 ? 0 : a > 100 ? 100 : a));
            res = 0;
        }
        break;
    }
    case OP_ON:
        if (slot_ok) {
            gp_app_remote_on(a, b != 0);
            res = 0;
        }
        break;
    case OP_PLACE: res = place(a, b, c); break;
    case OP_MOVE:
        if (slot_ok && b >= 0 && b < GP_PLACES) {
            int other = cell_block(&rv, b);
            if (other >= 0)
                rv.cell[other] = rv.cell[a];
            rv.cell[a] = (uint8_t)b;
            res = routed_change(&rv);
        }
        break;
    case OP_INSERT: res = insert(a, b, c); break;
    case OP_REMOVE:
        if (slot_ok) {
            rv.cell[a] = 0xff;
            res = routed_change(&rv);
        }
        break;
    case OP_REPLACE:
        if (slot_ok) {
            struct gp_item it;
            int cell = gp_app_place(a);
            if (!gp_fx_item(b, c, &it))
                break;
            if (b == gp_fx_menu(a)) {
                gp_app_remote_model(a, it.id);
                res = 0;
            } else {                    /* another kind: out of the chain, a new block in its cell */
                rv.cell[a] = 0xff;
                gp_app_remote_route(&rv);
                res = place(cell, b, c) < 0 ? E_EDIT : 0;
            }
        }
        break;
    case OP_ROUTE:
        if (a >= 0 && a < ROUTE_MODES) {
            rv.mode = (uint8_t)a, rv.split = (uint8_t)b, rv.merge = (uint8_t)c;
            gp_app_remote_route(&rv);
            res = 1;
        }
        break;
    case OP_JOINT:
        if (a >= 0 && a < JOINT_PARAMS) {
            rv.joint[a] = (uint8_t)(b < 0 ? 0 : b > 100 ? 100 : b);
            res = routed_change(&rv);
        }
        break;
    case OP_NAME: {
        unsigned len = n >= 21 ? p[20] : 0;
        if (len > PRESET_NAME_LEN)
            len = PRESET_NAME_LEN;
        if (21 + len > n)
            len = n > 21 ? n - 21 : 0;
        memcpy(save_name, p + 21, len);
        save_name[len] = 0;
        named = 1;
        res = 0;
        break;
    }
    case OP_SAVE:
        if (a >= 0 && a < PRESET_COUNT) {
            res = gp_app_remote_save(a, named ? save_name : gp_app_preset_name()) ? E_FLASH : 0;
            named = 0;
        }
        break;
    default: break;
    }
    track();
    w32(0, op), w32(4, (uint32_t)res), w32(8, gen);
    link_send(cmd, out, 12);
}

static void vfx_about_msg(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    static uint8_t body[8 + VFX_ABOUT];
    int len = n >= 8 ? vfx_describe(body, r32(p), r32(p + 4)) : 0;
    memcpy(out, body, (size_t)len);
    link_send(cmd, out, (uint32_t)len);
}

static void vfx_write_msg(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    uint32_t slot = n >= 4 ? r32(p) : 0;
    int status = n > 4 && slot >= 1 && slot <= VFX_SLOTS ? vfx_write((int)slot, p + 4, (int)(n - 4)) : VFX_NO_SLOT;
    answer(cmd, slot, status);
}

#ifndef WAVEOD_LINUX
/* ---- user IRs and NAM captures on the GP-150's slots (ui/gp150/gp_slots.h) ------------------------------------------
   The editor's own messages (editor/media_msgs.c: groups 4 and 8, and 0x1F000010 clones). The IRs here are the engine's,
   2048 samples at 48 kHz; a client reads them from the flash, so 0x1F000000 answers for the user IR file system's range
   with one made up from the slots, in the layout waveod-desktop uses at 48 kHz (wavebox-web/src/proto/irs.ts). */
#define CMD_WV_FLASH     0x1F000000u
#define CMD_WV_CLONES    0x1F000010u
#define CMD_IR_NAMES     0x14000000u
#define CMD_IR_DATA      0x14000001u
#define CMD_IR_RENAME    0x14000002u
#define CMD_IR_ACK       0x14000003u
#define CMD_CLONE_NAMES  0x18000000u
#define CMD_CLONE_DATA   0x18000001u
#define CMD_CLONE_RENAME 0x18000002u
#define CMD_CLONE_ACK    0x18000003u

#define IRFS_AT      0x753000u          /* fw/flash_map.h FLASH_USER_IR_FS */
#define IRFS_SIZE    0x2D000u
#define IRFS_SECTOR  0x1000u
#define IRFS_ENTRY   32u
#define NAME_FIELD   17
#define SLOT_AT_NAME 12                 /* a slot write: {u32 slot, u32 0, u32 sum, char name[20], data} */
#define SLOT_AT_DATA 32

_Static_assert(SLOT_AT_DATA + GP_SLOT_DATA <= WORK_MAX, "a slot write fits");

static void irfs_read(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    uint32_t off = n >= 8 ? r32(p) : 0, len = n >= 8 ? r32(p + 4) : 0;
    if (off < IRFS_AT || off >= IRFS_AT + IRFS_SIZE || len > IRFS_AT + IRFS_SIZE - off || len > WORK_MAX - 8)
        return;                         /* no other part of the flash is told */
    uint32_t from = off - IRFS_AT, to = from + len;
    uint8_t *d = out + 8;
    memset(d, 0xff, len);
    if (from < IRFS_SECTOR) {           /* the directory: one sector is enough for the 20 entries */
        static uint8_t dir[0x10 + GP_IR_SLOTS * IRFS_ENTRY];
        memset(dir, 0, sizeof dir);
        dir[0] = 0xFA, dir[1] = 0x5A;
        dir[5] = IRFS_SECTOR >> 8;
        dir[9] = GP_SLOT_DATA >> 8;
        dir[0xc] = GP_IR_SLOTS;
        dir[0xd] = IRFS_ENTRY;
        for (int i = 0; i < GP_IR_SLOTS; i++) {
            const struct gp_slot *h = gp_slot(i);
            uint8_t *e = dir + 0x10 + (unsigned)i * IRFS_ENTRY;
            if (!h)
                continue;
            e[0] = 'Z';
            e[2] = (uint8_t)(3 + i);    /* the data: after the three directory sectors, a slot each */
            memcpy(e + 8, h->name, sizeof h->name);
        }
        for (uint32_t at = from; at < to && at < sizeof dir; at++)
            d[at - from] = dir[at];
    }
    for (int i = 0; i < GP_IR_SLOTS; i++) {
        uint32_t at = 3 * IRFS_SECTOR + (uint32_t)i * GP_SLOT_DATA, a = from > at ? from : at,
                 b = to < at + GP_SLOT_DATA ? to : at + GP_SLOT_DATA;
        const uint8_t *data = a < b ? gp_slot_data(i) : 0;
        if (data)
            memcpy(d + (a - from), data + (a - at), b - a);
    }
    w32(0, off);
    w32(4, len);
    link_send(cmd, out, 8 + len);
}

/* the 17-byte names of `count` slots from `first`, at `at` of a payload of `size` bytes */
static void slot_names(uint32_t cmd, int first, int count, const char *empty, unsigned at, unsigned size)
{
    memset(out, 0, size);
    for (int i = 0; i < count; i++) {
        const struct gp_slot *h = gp_slot(first + i);
        char *name = (char *)out + at + NAME_FIELD * i;
        if (h) {
            memcpy(name, h->name, sizeof h->name);
            continue;
        }
        unsigned k = (unsigned)strlen(empty);
        memcpy(name, empty, k);
        if (i + 1 >= 10)
            name[k++] = (char)('0' + (i + 1) / 10);
        name[k] = (char)('0' + (i + 1) % 10);
    }
    link_send(cmd, out, size);
}

/* {slot, accepted, 0}; a response must be the engine's size, a capture one the engine runs */
static void slot_store(uint32_t ack, int first, int clone, const uint8_t *p, uint32_t n)
{
    uint32_t slot = n >= 4 ? r32(p) : ~0u, len = n > SLOT_AT_DATA ? n - SLOT_AT_DATA : 0, ok = 0;
    const uint8_t *data = p + SLOT_AT_DATA;
    int fits = clone ? len <= GP_SLOT_DATA && nam_capture_is(data, len) : len == GP_SLOT_DATA;
    if (slot < (clone ? GP_NAM_SLOTS : GP_IR_SLOTS) && fits) {
        ok = !gp_slot_write(first + (int)slot, (const char *)p + SLOT_AT_NAME, data, len);
        slots_changed = 1;              /* a failed write leaves the slot empty */
    }
    w32(0, slot);
    w32(4, ok);
    w32(8, 0);
    link_send(ack, out, 12);
}

/* {slot, name[20]}, not answered: the slot written again with its contents, from RAM */
static void slot_rename(int first, int count, const uint8_t *p, uint32_t n)
{
    uint32_t slot = n >= 4 + 16 ? r32(p) & 0xffff : ~0u;
    const struct gp_slot *h = slot < (uint32_t)count ? gp_slot(first + (int)slot) : 0;
    if (!h)
        return;
    uint32_t len = h->len;
    memcpy(out, gp_slot_data(first + (int)slot), len);
    if (!gp_slot_write(first + (int)slot, (const char *)p + 4, out, len))
        slots_changed = 1;
}

static void clones_msg(uint32_t cmd)
{
    memset(out, 0, GP_NAM_SLOTS * 40);
    for (int i = 0; i < GP_NAM_SLOTS; i++) {
        uint8_t *e = out + 40 * i;
        const struct gp_slot *s = gp_slot(GP_IR_SLOTS + i);
        if (!s)
            continue;                   /* kind 0: empty */
        const uint8_t *data = gp_slot_data(GP_IR_SLOTS + i);
        const struct nam_capture *h = (const struct nam_capture *)data;
        e[0] = 4;                       /* enum wv_clone (editor/wv_msgs.c): a broken capture */
        if (nam_capture_is(data, s->len)) {
            if (crc32(0, data + NAM_CAPTURE_HEADER, A2_NUM_WEIGHTS * 4) == h->crc)
                e[0] = h->sample_rate > 47000.0f ? 3 : 2;       /* 48 kHz, 44.1 kHz */
            memcpy(e + 4, &h->sample_rate, 4);
            memcpy(e + 8, &h->loudness, 4);
            memcpy(e + 12, &h->crc, 4);
            memcpy(e + 16, &h->flags, 4);
        }
        e[1] = 1;
        memcpy(e + 20, s->name, sizeof s->name);
    }
    link_send(cmd, out, GP_NAM_SLOTS * 40);
}

static void slot_msg(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    switch (cmd) {
    case CMD_WV_FLASH: irfs_read(cmd, p, n); break;
    case CMD_WV_CLONES: clones_msg(cmd); break;
    case CMD_IR_NAMES: slot_names(cmd, 0, GP_IR_SLOTS, "User IR ", 160, 500); break;
    case CMD_IR_DATA: slot_store(CMD_IR_ACK, 0, 0, p, n); break;
    case CMD_IR_RENAME: slot_rename(0, GP_IR_SLOTS, p, n); break;
    case CMD_CLONE_NAMES: slot_names(cmd, GP_IR_SLOTS, 10, "Clone ", 80, 0xfc); break;
    case CMD_CLONE_DATA: slot_store(CMD_CLONE_ACK, GP_IR_SLOTS, 1, p, n); break;
    case CMD_CLONE_RENAME: slot_rename(GP_IR_SLOTS, GP_NAM_SLOTS, p, n); break;
    default: break;
    }
}
#else
static void slot_msg(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    (void)cmd, (void)p, (void)n;
}
#endif

static void dispatch(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    switch (cmd) {
    case CMD_WV_INFO: info(cmd); break;
    case CMD_WV_LIST: list(cmd); break;
    case CMD_WV_GET: get(cmd, p, n); break;
    case CMD_WV_PUT: put(cmd, p, n); break;
    case CMD_WV_LOAD: load(cmd, p, n); break;
    case CMD_WV_DESCRIBE: describe(cmd, p, n); break;
    case CMD_WV_MOVE: move_msg(cmd, p, n); break;
    case CMD_WV_COPY: copy_msg(cmd, p, n); break;
    case CMD_WV_ERASE: erase_msg(cmd, p, n); break;
    case CMD_WV_RIG: rig_msg(cmd); break;
    case CMD_WV_BLOCK: block_msg(cmd, p, n); break;
    case CMD_WV_CATALOG: catalog_msg(cmd, p, n); break;
    case CMD_WV_EDIT: edit_msg(cmd, p, n); break;
    case CMD_BOX_VFX_INFO: {
        static uint8_t slots[VFX_INFO];
        vfx_info(slots);
        link_send(cmd, slots, VFX_INFO);
        break;
    }
    case CMD_BOX_VFX_ABOUT: vfx_about_msg(cmd, p, n); break;
    case CMD_BOX_VFX_WRITE: vfx_write_msg(cmd, p, n); break;
    case CMD_BOX_VFX_RELOAD:
        reload = 1;
        answer(cmd, 0, 0);
        break;
    default: slot_msg(cmd, p, n); break; /* else the engine has nothing there */
    }
}

static void on_transfer(const uint8_t *data, int len, int flag)
{
    (void)flag;
    for (int at = 0; at + 8 <= len;) {
        uint32_t cmd = r32(data + at), n = r32(data + at + 4);
        if (n > (uint32_t)(len - at - 8))
            break;
        uint32_t size = WORK_MAX;
        if (n == 0 || lzo1x_decompress(data + at + 8, n, in, &size) != 0)
            size = 0;                   /* as the original: it carries on with whatever came out */
        uint32_t group = cmd >> 24 & 0xf;
        if (group == 0xf || group == 4 || group == 8)
            dispatch(cmd, in, size);
        at += (int)n + 8;
    }
}

void box_msgs_init(void)
{
    link_init(on_transfer);
}

void box_msgs_feed(const uint8_t *buf, int n)
{
    link_feed(buf, n);
}

void box_msgs_poll(void)
{
    link_poll();
}

int box_msgs_slots_changed(void)
{
    int was = slots_changed;
    slots_changed = 0;
    return was;
}

int box_msgs_reload(void)
{
    return reload;
}

void box_msgs_reloaded(void)
{
    reload = 0;
}
