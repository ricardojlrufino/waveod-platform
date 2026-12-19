/* See suite.h. An object: 01, CRC-8 of byte 4 on, u16 length - 4, operation (0 write, 3 read or report), tag >> 12,
 * u16 tag twice, u16 size, then the data. The tags 0x1000 to 0x1003 are those of the VFX specification (vfx.h). */
#include "board/gp150/suite.h"
#include <string.h>
#include "board/gp150/board.h"
#include "fw/bytes.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_presets.h"

enum { T_VFX_WRITE = 0x1000, T_VFX_ABOUT, T_VFX_RESTART, T_VFX_INFO, T_LIST = 0x1010, T_SAVE = 0x1020, T_HELLO = 0x1070, T_PRESET = 0x3011, T_ON = 0x3031, T_MODEL = 0x3032,
       T_KNOB = 0x3033, T_ORDER = 0x3034, T_CHANGED = 0x3070,
       T_ROUTE = 0x3090 };       /* ours, not the Suite's: struct gp_route_view */
enum { OP_WRITE = 0, OP_READ = 3 };

#define HEAD 12
#define ACTIVE 0xffffu
#define MANY 4                          /* differences from which the whole preset is told */

static uint8_t crc8(const uint8_t *p, int n)
{
    uint8_t c = 0;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++)
            c = (uint8_t)(c & 0x80 ? c << 1 ^ 0x31 : c << 1);
    }
    return c;
}

static uint16_t crc16_modbus(const uint8_t *p, int n)
{
    uint16_t c = 0xffff;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++)
            c = (uint16_t)(c & 1 ? c >> 1 ^ 0xa001 : c >> 1);
    }
    return c;
}

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, v);
    put16(p + 2, v >> 16);
}

static void put_float(uint8_t *p, float f)
{
    uint32_t v;
    memcpy(&v, &f, 4);
    put32(p, v);
}

/* ---- objects --------------------------------------------------------------------------------------------- */

static void ready(struct suite *s, int len)
{
    put16(s->object + 2, (uint32_t)len - 4);
    s->object[0] = 1;
    s->object[1] = crc8(s->object + 4, len - 4);
    s->len = len;
    s->at = 0;
    s->part = 0;
    s->seq = (uint8_t)(s->seq % 127 + 1);
}

/* an object of `n` bytes of data, zeroed: where they go */
static uint8_t *begin(struct suite *s, uint32_t tag, int n)
{
    uint8_t *o = s->object;
    memset(o, 0, (size_t)(HEAD + n));
    o[4] = OP_READ;
    o[5] = (uint8_t)(tag >> 12);
    put16(o + 6, tag);
    put16(o + 8, tag);
    put16(o + 10, (uint32_t)n);
    return o + HEAD;
}

static void send_list(struct suite *s)
{
    uint8_t *p = begin(s, T_LIST, 20 * SUITE_PRESETS);
    for (int n = 0; n < SUITE_PRESETS; n++, p += 20) {
        char name[PRESET_NAME_LEN + 1];
        gp_presets_name(n, name);
        put16(p, (uint32_t)n);
        p[2] = 1;                       /* the user's: all can be written */
        for (int i = 0; i < 12 && name[i]; i++)
            p[4 + i] = (uint8_t)name[i];
    }
    ready(s, HEAD + 20 * SUITE_PRESETS);
}

/* the preset's tree: offsets in the object */
enum { P_INDEX = 12, P_TREE = 16, P_CONTENT = 20, P_INFO = 40, P_CHAIN = 124, P_50 = 956, P_60 = 972, P_CHANGED = 1088,
       P_80 = 1096, P_LEN = 1136, P_COVERED = 1112, RECORD = 68 };

static uint8_t *leaf(uint8_t *o, int at, uint32_t tag, int n)
{
    put16(o + at, tag);
    put16(o + at + 2, (uint32_t)n);
    return o + at + 4;
}

static void send_preset(struct suite *s, int n)
{
    /* what is not known of the original's, as it sent it */
    static const uint8_t content[20] = { 0, 0, 0, 0, 0xff, 0xff, 0x0c, 0, 0x10, 0x0c, 0x0f, 3, 3, 3, 4, 0x10, 0x28 };
    struct gp_preset_view v;
    gp_presets_view(n, &v);
    uint8_t *o = s->object, *p;
    begin(s, T_PRESET, P_LEN - HEAD);
    put32(o + P_INDEX, (uint32_t)n);
    put16(o + P_TREE, 0x3010);
    put16(o + P_TREE + 2, P_COVERED);
    memcpy(o + P_CONTENT, content, sizeof content);
    o[P_CONTENT + 19] = 0xc8;

    p = leaf(o, P_INFO, 0x3020, 80);
    put16(p, (uint32_t)v.bpm);
    put16(p + 2, 50);
    for (int i = 0; i < 31 && v.name[i]; i++)
        p[8 + i] = (uint8_t)v.name[i];

    p = leaf(o, P_CHAIN, 0x3030, 828);
    memcpy(p, v.order, GP_MENUS);
    for (int m = 0; m < GP_MENUS; m++) {
        uint8_t *r = p + GP_MENUS + RECORD * m;
        put32(r, v.on[m]);
        put32(r + 4, v.id[m]);
        for (int k = 0; k < GP_KNOBS; k++)
            put_float(r + 8 + 4 * k, v.knob[m][k]);
    }

    p = leaf(o, P_50, 0x3050, 12);
    put32(p, 12);
    put32(p + 4, 13);
    put32(p + 8, 4);
    p = leaf(o, P_60, 0x3060, 112);
    put32(p, 11);
    for (int i = 0; i < 9; i++) {       /* nothing assigned */
        put_float(p + 8 + 12 * i, 100.0f);
        if (i < 8)
            put32(p + 12 + 12 * i, 0xffff);
    }
    int changed = n == gp_state.preset && gp_state.changed;
    put32(leaf(o, P_CHANGED, 0x3070, 4), (uint32_t)changed);
    leaf(o, P_80, 0x3080, 36);

    uint16_t c = crc16_modbus(o + P_CONTENT, P_COVERED);
    o[P_CONTENT + 2] = (uint8_t)(c >> 8);
    o[P_CONTENT + 3] = (uint8_t)c;
    ready(s, P_LEN);

    if (n != gp_state.preset)
        return;
    s->preset = n;
    s->changed = changed;
    memcpy(s->order, v.order, sizeof s->order);
    memcpy(s->on, v.on, sizeof s->on);
    memcpy(s->id, v.id, sizeof s->id);
    memcpy(s->knob, v.knob, sizeof s->knob);
}

static void send_route(struct suite *s)
{
    gp_app_route(&s->route);
    memcpy(begin(s, T_ROUTE, sizeof s->route), &s->route, sizeof s->route);
    ready(s, HEAD + (int)sizeof s->route);
}

/* ---- what is told without being asked ------------------------------------------------------------------- */

static void tell_changed(struct suite *s)
{
    uint8_t *p = begin(s, T_CHANGED, 4);
    s->changed = gp_state.changed != 0;
    put32(p, (uint32_t)s->changed);
    put16(s->object + 10, 0);           /* as the original */
    ready(s, HEAD + 4);
}

/* the first difference between what plays and what the other side knows; 0 = none */
static int tell(struct suite *s)
{
    struct gp_preset_view v;
    if (s->blocks) {                    /* first: what the indexes below are */
        struct gp_route_view route;
        gp_app_route(&route);
        if (memcmp(&route, &s->route, sizeof route)) {
            send_route(s);
            return 1;
        }
    }
    if (s->preset != gp_state.preset) {
        send_preset(s, (int)gp_state.preset);
        return 1;
    }
    gp_app_playing(&v);
    int n = memcmp(v.order, s->order, sizeof v.order) != 0;
    for (int m = 0; m < GP_MENUS; m++) {
        n += v.on[m] != s->on[m];
        if (v.id[m] != s->id[m])
            n++;
        else
            for (int k = 0; k < GP_KNOBS; k++)
                n += v.knob[m][k] != s->knob[m][k];
    }
    if (n >= MANY) {
        send_preset(s, (int)gp_state.preset);
        return 1;
    }
    if (n && memcmp(v.order, s->order, sizeof v.order)) {
        memcpy(begin(s, T_ORDER, GP_MENUS), v.order, GP_MENUS);
        memcpy(s->order, v.order, sizeof v.order);
        ready(s, HEAD + GP_MENUS);
        return 1;
    }
    for (int m = 0; n && m < GP_MENUS; m++) {
        if (v.id[m] != s->id[m]) {      /* it comes with its default values on both sides */
            uint8_t *p = begin(s, T_MODEL, 8);
            put32(p, s->id[m] = v.id[m]);
            p[4] = (uint8_t)m;
            memcpy(s->knob[m], v.knob[m], sizeof v.knob[m]);
            ready(s, HEAD + 8);
            return 1;
        }
        if (v.on[m] != s->on[m]) {
            uint8_t *p = begin(s, T_ON, 4);
            p[0] = (uint8_t)m;
            p[1] = s->on[m] = v.on[m];
            ready(s, HEAD + 4);
            return 1;
        }
        for (int k = 0; k < GP_KNOBS; k++)
            if (v.knob[m][k] != s->knob[m][k]) {
                uint8_t *p = begin(s, T_KNOB, 12);
                put32(p, v.id[m]);
                put_float(p + 4, s->knob[m][k] = v.knob[m][k]);
                p[8] = (uint8_t)m;
                p[9] = (uint8_t)k;
                ready(s, HEAD + 12);
                return 1;
            }
    }
    if (s->changed != (gp_state.changed != 0)) {
        tell_changed(s);
        return 1;
    }
    return 0;
}

/* what was saved: the only object with a head of 8 bytes */
static void send_saved(struct suite *s, int n)
{
    char name[PRESET_NAME_LEN + 1];
    uint8_t *o = s->object;
    memset(o, 0, 28);
    put16(o + 4, T_SAVE);
    put16(o + 6, 20);
    put32(o + 8, (uint32_t)n);
    gp_presets_name(n, name);
    for (int i = 0; i < 16 && name[i]; i++)
        o[12 + i] = (uint8_t)name[i];
    ready(s, 28);
}

/* ---- installed effects ---------------------------------------------------------------------------------- */

static int restart;

int suite_restart(void) { return restart; }
void suite_restarted(void) { restart = 0; }

static void send_status(struct suite *s, uint32_t tag, uint32_t status, uint32_t slot)
{
    uint8_t *p = begin(s, tag, 4);
    put16(p, status);
    put16(p + 2, slot);
    ready(s, HEAD + 4);
}

/* the body of the answer to 0x1004 (an effect of a block's list): its length; `p` has room for 8 + VFX_ABOUT */
int suite_about(uint8_t *p, uint32_t block, uint32_t index)
{
    int count = 0, installed = 0, menu = vfx_menu((int)block), n = 8;
#ifdef WAVEOD_LINUX
    if (block == VFX_BLOCKS)                    /* one more: CAB, for the user IRs (platform/linux/ir.c) */
        menu = 6;
#endif
#ifdef WAVEOD_A64
    if (block == VFX_BLOCKS)                    /* no list of this box is built into the panel: CAB, */
        menu = 6;
    if (block == VFX_BLOCKS + 1)                /* and VOL too */
        menu = 11;
#endif
    memset(p, 0, 8 + VFX_ABOUT);
    const uint8_t *entry = menu < 0 ? 0 : fx_entry(menu, (int)index, &count, &installed);
    p[0] = (uint8_t)block;
    put16(p + 2, index);
    put16(p + 4, (uint32_t)count);
    if (entry) {
        p[1] = (uint8_t)installed;
        n += vfx_about(entry, (int)block, p + 8);
    }
#ifdef WAVEOD_A64
    p[1] = (uint8_t)(installed | 2);            /* bit 1: these lists are the whole catalogue */
#endif
    return n;
}

static void send_about(struct suite *s, uint32_t block, uint32_t index)
{
    uint8_t *p = begin(s, T_VFX_ABOUT, 8 + VFX_ABOUT);
    int n = suite_about(p, block, index);
    put16(s->object + 10, (uint32_t)n);
    ready(s, HEAD + n);
}

int suite_next(struct suite *s, int max, const uint8_t **part, int *total, int *offset)
{
    gp_app_remote_blocks(s->blocks);
    if (s->at >= s->len) {
        if (s->nasked) {
            unsigned tag = s->asked[0].tag, index = s->asked[0].index, more = s->asked[0].more;
            s->nasked--;
            memmove(s->asked, s->asked + 1, sizeof s->asked[0] * (size_t)s->nasked);
            if (tag == T_LIST) {
                send_list(s);
            } else if (tag == T_SAVE) {
                send_saved(s, (int)index);
            } else if (tag == T_CHANGED) {
                tell_changed(s);
            } else if (tag == T_ROUTE) {
                send_route(s);
            } else if (tag == T_VFX_WRITE || tag == T_VFX_RESTART) {
                send_status(s, tag, more, index);
                restart |= tag == T_VFX_RESTART;
            } else if (tag == T_VFX_ABOUT) {
                send_about(s, more, index);
            } else if (tag == T_VFX_INFO) {
                vfx_info(begin(s, T_VFX_INFO, VFX_INFO));
                ready(s, HEAD + VFX_INFO);
            } else if (tag == T_HELLO) {
                put32(begin(s, T_HELLO, 4), 1);
                put16(s->object + 10, 8);       /* as the original */
                ready(s, HEAD + 4);
            } else {
                send_preset(s, index == ACTIVE ? (int)gp_state.preset : (int)index);
            }
        } else if (!s->open || !tell(s)) {
            return 0;
        }
    }
    int n = s->len - s->at;
    n = n > max ? max : n;
    *part = s->object + s->at;
    *total = s->len;
    *offset = s->at;
    s->at += n;
    s->part++;
    return n;
}

/* ---- requests -------------------------------------------------------------------------------------------- */

static void ask_more(struct suite *s, unsigned tag, unsigned index, unsigned more)
{
    if (s->nasked == SUITE_ASKED)
        return;
    s->asked[s->nasked].tag = (uint16_t)tag;
    s->asked[s->nasked].more = (uint16_t)more;
    s->asked[s->nasked++].index = (uint16_t)index;
}

static void ask(struct suite *s, unsigned tag, unsigned index) { ask_more(s, tag, index, 0); }

void suite_close(struct suite *s)
{
    s->open = s->nasked = s->len = s->at = s->blocks = 0;
}

/* Each change is written down as done, as the other side will show it: where the pedal did otherwise (no DSP left, a
 * value out of its range), tell() finds the difference and corrects it. */
static int take_write(struct suite *s, unsigned tag, const uint8_t *p, int n)
{
    if (tag == T_ON && n >= 2 && p[0] < GP_MENUS) {
        s->on[p[0]] = p[1] != 0;
        gp_app_remote_on(p[0], p[1] != 0);
    } else if (tag == T_MODEL && n >= 5 && p[4] < GP_MENUS) {
        int m = p[4];
        struct gp_preset_view v;
        if (s->blocks && n >= 7 && gp_app_place(m) < 0) {
            gp_app_remote_add(m, p[5], p[6], rd32(p));
            memset(&s->route, 0xfe, sizeof s->route);   /* told again, refused (place taken, no memory) or not */
        } else
            gp_app_remote_model(m, rd32(p));
        gp_app_playing(&v);
        s->id[m] = rd32(p);
        memcpy(s->knob[m], v.knob[m], sizeof s->knob[m]);
    } else if (tag == T_KNOB && n >= 10 && p[8] < GP_MENUS && p[9] < GP_KNOBS) {
        uint32_t id = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
        float value;
        memcpy(&value, p + 4, 4);
        if (!(value > -1e6f && value < 1e6f))
            return 1;
        s->knob[p[8]][p[9]] = value;
        gp_app_remote_knob(p[8], id, p[9], value);
    } else if (tag == T_ORDER && n >= GP_MENUS) {
        memcpy(s->order, p, GP_MENUS);
        gp_app_remote_order(p);
    } else if (tag == T_ROUTE && n >= (int)sizeof s->route) {
        struct gp_route_view v;                 /* tell() answers with what was done with it */
        memcpy(&v, p, sizeof v);
        s->route = v;
        gp_app_remote_route(&v);
    } else if (tag == T_SAVE && n >= 4) {
        char name[17];
        uint32_t to = rd32(p);
        int i = 0;
        for (; i < 16 && 4 + i < n && p[4 + i]; i++)
            name[i] = (char)p[4 + i];
        name[i] = 0;
        if (to < GP_PRESETS && !gp_app_remote_save((int)to, name)) {
            s->preset = (int)to;
            ask(s, T_CHANGED, 0);
            ask(s, T_SAVE, to);
        }
    } else if (tag == T_VFX_WRITE && n >= 4) {
        ask_more(s, tag, rd16(p), (unsigned)vfx_write(rd16(p), p + 4, n - 4));
    } else if (tag == T_VFX_RESTART && n == 4 && !memcmp(p, "VFXR", 4)) {
        ask(s, tag, 0);
    } else {
        return 0;
    }
    return 1;
}

int suite_take(struct suite *s, const uint8_t *body, int len)
{
    if (len < 8 || rd16(body + 2) != rd16(body + 4) || body[1] != body[3] >> 4)
        return 0;
    unsigned tag = rd16(body + 2);
    const uint8_t *p = body + 8;
    int n = len - 8;
    int known = 1;
    gp_app_remote_blocks(s->blocks);
    if (!s->open) {                     /* changes count from here, what this message does included */
        struct gp_preset_view v;
        gp_app_playing(&v);
        s->open = 1;
        s->preset = (int)gp_state.preset;
        s->changed = gp_state.changed != 0;
        memcpy(s->order, v.order, sizeof s->order);
        memcpy(s->on, v.on, sizeof s->on);
        memcpy(s->id, v.id, sizeof s->id);
        memcpy(s->knob, v.knob, sizeof s->knob);
    }
    if (body[0] == OP_WRITE)
        known = take_write(s, tag, p, n);
    else if (body[0] != OP_READ)
        known = 0;
    else if (tag == T_ROUTE)
        ask(s, tag, 0), s->blocks = 1;
    else if (tag == T_LIST || tag == T_HELLO || tag == T_CHANGED || tag == T_VFX_INFO)
        ask(s, tag, 0);
    else if (tag == T_VFX_ABOUT && n >= 4)
        ask_more(s, tag, rd16(p + 2), p[0]);
    else if (tag == T_PRESET && n >= 3 && p[2] == 1 && (rd16(p) < GP_PRESETS || rd16(p) == ACTIVE))
        ask(s, tag, rd16(p));
    else if (tag == T_PRESET && n >= 3 && p[2] == 0 && rd16(p) < GP_PRESETS)
        gp_app_remote_preset(rd16(p));  /* told by tell() */
    else
        known = 0;
    return known;
}
