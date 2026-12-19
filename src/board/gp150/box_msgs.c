/* see box_msgs.h */
#include "board/gp150/box_msgs.h"
#include <string.h>
#include "board/gp150/suite.h"
#include "board/gp150/vfx.h"
#include "editor/link.h"
#include "editor/lzo.h"
#include "fw/preset_format.h"
#include "fw/wv_preset.h"
#include "fw/wv_store.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_presets.h"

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

static uint8_t in[WORK_MAX], out[WORK_MAX];
static int reload;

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

static void vfx_about_msg(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    static uint8_t body[8 + VFX_ABOUT];
    int len = n >= 8 ? suite_about(body, r32(p), r32(p + 4)) : 0;
    memcpy(out, body, (size_t)len);
    link_send(cmd, out, (uint32_t)len);
}

static void vfx_write_msg(uint32_t cmd, const uint8_t *p, uint32_t n)
{
    uint32_t slot = n >= 4 ? r32(p) : 0;
    int status = n > 4 && slot >= 1 && slot <= VFX_SLOTS ? vfx_write((int)slot, p + 4, (int)(n - 4)) : VFX_NO_SLOT;
    answer(cmd, slot, status);
}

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
    default: break;                     /* the engine has nothing there */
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
        if ((cmd >> 24 & 0xf) == 0xf)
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

int box_msgs_reload(void)
{
    return reload;
}

void box_msgs_reloaded(void)
{
    reload = 0;
}
