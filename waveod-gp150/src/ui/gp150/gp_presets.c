/* See gp_presets.h. */
#include "ui/gp150/gp_presets.h"
#include <string.h>
#include "fw/bytes.h"
#include "fw/flash_map.h"
#include "fw/wv_preset.h"
#include "fw/wv_store.h"
#include "platform/flash.h"
#include "platform/sdram.h"
#include "ui/gp150/gp_app.h"
#include "ui/gp150/gp_midi.h"
#include "ui/gp150/gp_eq.h"
#include "ui/i18n.h"

_Static_assert(SCENE_COUNT == GP_SCENES, "the screen shows A..D");
_Static_assert(FLASH_WV_STORE == GP_STORE_AT && FLASH_WV_STORE_SIZE == GP_STORE_SIZE, "CMakeLists.txt: GP150_STORE");

static int writable;                    /* the store's area holds nothing but ours */
static struct preset looked SDRAM_BSS;   /* gp_presets_view's */
static struct preset work SDRAM_BSS, base SDRAM_BSS;    /* too large for the stack; base: what a preset never saved starts from */
static struct preset_scenes scenes;     /* of the preset in use; the active one is what plays (gp_state.scene) */
static int chosen;                      /* a scene was picked since the preset was loaded */
static uint8_t data[WVP_MAX] SDRAM_BSS;

/* the first presets, to have something to play; bits of the blocks: PRE 0, WAH 1, DST 2, NS 3, AMP 4, NR 5, CAB 6,
   EQ 7, MOD 8, DLY 9, RVB 10, VOL 11 */
static const struct { const char *name; uint16_t on; uint8_t sel; } factory[] = {
    { "Drive", 0x004, 2 }, { "Chorus", 0x100, 8 }, { "Drive + Delay", 0x204, 9 }, { "Ambient", 0x700, 10 },
    { "Clean amp", 0x450, 4 }, { "Amp + Drive", 0x054, 4 },
};
#define FACTORY ((int)(sizeof factory / sizeof factory[0]))

/* settings: record 2 of the map's type: u8 version, u8 brightness, u16 A4, u8 stomp, u8 bt, u8 preset, u8 minutes until
 * the screen goes dark, u8 outputs (bit 0 / 1 = L / R without the cabinet, bit 2 = R copies L), u8 language, u8 jack, u8 USB dry; the last seven not
 * in the older records */
#define SETTINGS_KEY 2
#define SETTINGS_LEN 12
#define SETTINGS_OLD 5
#define MIDI_KEY 3                      /* the global MIDI table: a control table chunk (fw/wv_preset.h) */
#define MIDI_BYTES 512
#define EQ_KEY 4                        /* the global EQ: u8 version, u8 on, the parameters as floats */
#define EQ_LEN (2 + (int)sizeof gp_eq.p)
static struct preset_controls table SDRAM_BSS;   /* too large for the stack */

/* the factory chain, the NR first: each block of the menu of its number (no NS, which has no model), one place free */
static const int8_t start_chain[GP_PLACES] = { 5, 0, 1, 2, 4, 6, 7, 8, 9, 10, 11, -1 };

/* ---- scenes ---------------------------------------------------------------------------------------------- */

static uint16_t on_now(void)
{
    uint16_t on = 0;
    for (int place = 0; place < GP_PLACES; place++) {
        int b = gp_state.chain[place];
        if (b >= 0 && gp_state.on[b])
            on |= (uint16_t)(1u << b);
    }
    return on;
}

/* as waveod: until a scene is picked (or the preset has some), a change is the preset's, the same in all four */
static int editing(void)
{
    work.scenes = scenes;
    return chosen || preset_scenes_used(&work);
}

/* what plays into the active scene */
static void keep_scene(void)
{
    int active = scenes.active;
    uint16_t on = on_now();
    for (int n = 0; n < SCENE_COUNT; n++)
        if (n == active || !editing())
            scenes.on[n] = on;
    for (int i = 0; i < scenes.nparams; i++) {
        float knobs[GP_KNOBS];
        gp_fx_knobs(scenes.param[i].slot, knobs);
        scenes.param[i].value[active] = knobs[scenes.param[i].knob];
    }
}

static int find_param(int block, int knob)
{
    for (int i = 0; i < scenes.nparams; i++)
        if (scenes.param[i].slot == block && scenes.param[i].knob == knob)
            return i;
    return -1;
}

void gp_presets_turned(int block, const float before[PRESET_KNOBS])
{
    if (!editing())
        return;
    float now[GP_KNOBS];
    gp_fx_knobs(block, now);
    for (int k = 0; k < PRESET_KNOBS; k++)
        if (now[k] != before[k] && scenes.nparams < SCENE_PARAMS && find_param(block, k) < 0) {
            struct scene_param *p = &scenes.param[scenes.nparams++];
            p->slot = (int8_t)block;
            p->knob = (int8_t)k;
            for (int n = 0; n < SCENE_COUNT; n++)
                p->value[n] = before[k];
        }
}

void gp_presets_new_model(int block)
{
    work.scenes = scenes;
    preset_scene_forget(&work, block);
    scenes = work.scenes;
}

void gp_presets_placed(int block, int present)
{
    gp_presets_new_model(block);
    for (int n = 0; n < SCENE_COUNT; n++) {
        scenes.on[n] &= (uint16_t)~(1u << block);
        if (present && gp_state.on[block])
            scenes.on[n] |= (uint16_t)(1u << block);
    }
}

int gp_presets_scene_blocks(int n)
{
    if (n != scenes.active)
        return scenes.on[n];
    int mask = 0;                               /* the one playing: as the blocks are now */
    for (int b = 0; b < GP_BLOCKS; b++)
        mask |= (gp_state.on[b] != 0) << b;
    return mask;
}

void gp_presets_scene(int n)
{
    if (n < 0 || n >= SCENE_COUNT)
        return;
    keep_scene();
    chosen = 1;
    scenes.active = (uint8_t)n;
    gp_state.scene = n;
    for (int i = 0; i < scenes.nparams; i++) {
        int b = scenes.param[i].slot;
        float knobs[GP_KNOBS];
        gp_fx_knobs(b, knobs);
        knobs[scenes.param[i].knob] = scenes.param[i].value[n];
        gp_fx_set_knobs(b, knobs);
    }
    for (int b = 0; b < GP_BLOCKS; b++)         /* the ones that go off first: they make room for the others */
        if (gp_state.on[b] && !(scenes.on[n] >> b & 1)) {
            gp_state.on[b] = 0;
            gp_fx_enable(b, 0);
        }
    for (int b = 0; b < GP_BLOCKS; b++)
        if (!gp_state.on[b] && (scenes.on[n] >> b & 1) && gp_app_place(b) >= 0 &&
            gp_app_cost() + gp_fx_cost(b) <= 100) {
            gp_state.on[b] = 1;
            gp_fx_enable(b, 1);
        }
}

/* ---- the store ------------------------------------------------------------------------------------------- */

static void route_take(const struct preset_route *r)
{
    gp_state.route_mode = r->mode;          /* the decoder refuses an unknown one */
    gp_state.split = r->split;
    gp_state.merge = r->merge;
    for (int k = 0; k < JOINT_PARAMS; k++)
        gp_state.joint[k] = r->joint[k];
}

static void snapshot(struct preset *p, const char *name)
{
    preset_clear(p, name);
    p->bpm = (uint16_t)gp_state.bpm;
    p->route.mode = (uint8_t)gp_state.route_mode;
    p->route.split = (uint8_t)gp_state.split;
    p->route.merge = (uint8_t)gp_state.merge;
    for (int k = 0; k < JOINT_PARAMS; k++)
        p->route.joint[k] = (uint8_t)gp_state.joint[k];
    for (int place = 0; place < GP_PLACES; place++) {
        int b = gp_state.chain[place];
        if (b < 0)
            continue;
        p->order[p->count++] = (int8_t)b;
        p->route.cell[b] = (int8_t)place;
        struct preset_slot *s = &p->slot[b];
        s->menu = (int8_t)gp_fx_menu(b);
        s->on = (uint8_t)gp_state.on[b];
        if (gp_fx_models(b)) {
            s->index = (int16_t)gp_fx_model(b);
            s->id = gp_fx_model_id(b, s->index);
            gp_fx_knobs(b, s->knobs);
        }
    }
    /* the footswitches' blocks as CTRL 1 / CTRL 2 of waveod's format */
    for (int foot = 0; foot < 2; foot++)
        for (int b = 0; b < GP_BLOCKS; b++)
            p->ctrl[foot][b] = (uint8_t)(gp_state.stomp_blocks[foot] >> b & 1);
    preset_controls_legacy(p, &p->controls);
    gp_midi_give(&p->controls, &gp_links_preset);
    for (int k = 0; k < QUICK_KNOBS; k++) {     /* the home screen's: the first three of the selected block */
        p->qk_target[k] = (int8_t)gp_state.sel;
        p->qk_param[k] = (int8_t)k;
    }
}

static const uint8_t *stored(int n, unsigned *len)
{
    return wvs_get(WVS_PRESET, n, len);
}

/* a preset never saved */
static void unsaved(int n, struct preset *p)
{
    memcpy(p, &base, sizeof *p);
    strncpy(p->name, n < FACTORY ? factory[n].name : T(MSG_MENU_LOOP_EMPTY), PRESET_NAME_LEN);
    int sel = n < FACTORY ? factory[n].sel : 2;
    for (int b = 0; b < GP_BLOCKS; b++)
        p->slot[b].on = (uint8_t)(n < FACTORY ? factory[n].on >> b & 1 : 0);
    for (int k = 0; k < QUICK_KNOBS; k++)
        p->qk_target[k] = (int8_t)sel;
    memset(p->ctrl, 0, sizeof p->ctrl);         /* the footswitches: the default */
    preset_controls_legacy(p, &p->controls);
    preset_scenes_reset(p);
}

void gp_presets_eq_load(void)
{
    unsigned len;
    const uint8_t *r = wvs_get(WVS_MAP, EQ_KEY, &len);
    gp_eq_defaults();
    if (!r || len != EQ_LEN || r[0] != 1)
        return;
    float p[EQ_PARAMS];
    memcpy(p, r + 2, sizeof p);
    for (int k = 0; k < EQ_PARAMS; k++)         /* out of range: the factory's */
        if (p[k] >= eq_param_ranges[k].min && p[k] <= eq_param_ranges[k].max)
            gp_eq.p[k] = p[k];
    gp_eq.on = r[1] != 0;
}

void gp_presets_eq_save(void)
{
    uint8_t now[EQ_LEN] = { 1, (uint8_t)gp_eq.on };
    memcpy(now + 2, gp_eq.p, sizeof gp_eq.p);
    unsigned len = 0;
    const uint8_t *r = wvs_get(WVS_MAP, EQ_KEY, &len);
    if (writable && !(r && len == EQ_LEN && !memcmp(r, now, EQ_LEN)))
        wvs_put(WVS_MAP, EQ_KEY, now, EQ_LEN);
}

void gp_presets_midi_load(void)
{
    unsigned len;
    const uint8_t *r = wvs_get(WVS_MAP, MIDI_KEY, &len);
    gp_links_global.n = 0;
    if (r && !wvp_decode_controls(r, len, &table))
        gp_midi_take(&gp_links_global, &table);
}

void gp_presets_midi_save(void)
{
    uint8_t now[MIDI_BYTES];
    preset_clear(&work, "");
    table = work.controls;
    table.count = 0;
    gp_midi_give(&table, &gp_links_global);
    int n = wvp_encode_controls(&table, now, sizeof now);
    unsigned len = 0;
    const uint8_t *r = wvs_get(WVS_MAP, MIDI_KEY, &len);
    if (n < 0 || !writable || (r && len == (unsigned)n && !memcmp(r, now, len)) || (!r && !gp_links_global.n))
        return;
    wvs_put(WVS_MAP, MIDI_KEY, now, (unsigned)n);
}

static int write(int n, const uint8_t *bytes, int len)
{
    return writable && !wvs_put(WVS_PRESET, n, bytes, (unsigned)len) ? 0 : -1;
}

void gp_presets_settings_load(void)
{
    unsigned len;
    const uint8_t *r = wvs_get(WVS_MAP, SETTINGS_KEY, &len);
    if (!r || len < SETTINGS_OLD || r[0] != 1)
        return;
    int a4 = rd16(r + 2);
    if (r[1] >= GP_BRIGHTNESS_MIN && r[1] <= 100)
        gp_state.brightness = r[1];
    if (a4 >= GP_A4_MIN && a4 <= GP_A4_MAX)
        gp_state.a4 = a4;
    gp_state.stomp = r[4] < FEET_MODES ? r[4] : FEET_PRESETS;
    gp_state.bt = len > 5 && r[5] != 0;
    if (len > 6 && r[6] < GP_PRESETS)
        gp_state.preset = r[6];
    if (len > 7 && r[7] <= 30)
        gp_state.screen_off = r[7];
    if (len > 8) {
        gp_state.no_cab = r[8] & 3;
        gp_state.mono_r = r[8] >> 2 & 1;
    }
    if (len > 9 && r[9] < LANG_COUNT)
        gp_state.language = r[9];
    if (len > 10 && r[10] < JACK_COUNT)
        gp_state.jack = r[10];
    if (len > 11)
        gp_state.usb_dry = r[11] & 3;
}

void gp_presets_settings_save(void)
{
    uint8_t now[SETTINGS_LEN] = { 1, (uint8_t)gp_state.brightness, (uint8_t)gp_state.a4,
                                  (uint8_t)(gp_state.a4 >> 8), (uint8_t)gp_state.stomp,
                                  (uint8_t)gp_state.bt, (uint8_t)gp_state.preset, (uint8_t)gp_state.screen_off,
                                  (uint8_t)(gp_state.no_cab | gp_state.mono_r << 2),
                                  (uint8_t)gp_state.language, (uint8_t)gp_state.jack,
                                  (uint8_t)gp_state.usb_dry };
    uint8_t stored[SETTINGS_LEN] = { 1, 100, 440 & 0xff, 440 >> 8, 0, 0, 0, 0, 0, 0, 0, 0 };   /* the factory's, where none */
    unsigned len;
    const uint8_t *r = wvs_get(WVS_MAP, SETTINGS_KEY, &len);
    if (r && len >= SETTINGS_OLD)
        memcpy(stored, r, len < SETTINGS_LEN ? len : SETTINGS_LEN);
    if (memcmp(now, stored, SETTINGS_LEN) && writable)
        wvs_put(WVS_MAP, SETTINGS_KEY, now, SETTINGS_LEN);
}

void gp_presets_factory(int presets)
{
    gp_state.brightness = 100;
    gp_state.a4 = 440;
    gp_state.stomp = gp_state.bt = gp_state.screen_off = 0;
    gp_state.mono_r = gp_state.no_cab = 0;
    gp_state.language = LANG_EN;
    gp_state.jack = JACK_FS;
    gp_state.usb_dry = 0;
    gp_jack(JACK_FS);
    gp_links_global.n = 0;
    gp_presets_midi_save();
    gp_eq_defaults();
    gp_presets_eq_save();
    if (!presets || !writable)
        return;
    for (int n = 0; n < PRESET_COUNT; n++) {    /* an empty record over each: as never saved */
        unsigned len;
        if (stored(n, &len) && len)
            wvs_put(WVS_PRESET, n, "", 0);
    }
}

int gp_presets_save(int n, const char *name)
{
    keep_scene();
    snapshot(&work, name);
    work.scenes = scenes;
    int len = wvp_encode(&work, data, sizeof data);
    return len < 0 ? -1 : write(n, data, len);
}

/* the chunks end where the data does: the decoder alone steps over one cut short */
static int whole(const uint8_t *p, int len)
{
    int at = 4;
    while (at + 3 <= len)
        at += 3 + rd16(p + at + 1);
    return at == len;
}

int gp_presets_store(int n, const uint8_t *bytes, int len)
{
    if (n < 0 || n >= PRESET_COUNT || len < 4 || len > WVP_MAX || !whole(bytes, len) ||
        wvp_decode(bytes, (unsigned)len, &work))
        return GP_STORE_BAD_RECORD;
    return write(n, bytes, len) ? GP_STORE_NOT_WRITTEN : GP_STORED;
}

int gp_presets_origin(int n, int *place)
{
    unsigned len;
    int stored_ok = n >= 0 && n < PRESET_COUNT && stored(n, &len) && len > 4;
    int origin = stored_ok ? 0 : n >= 0 && n < FACTORY ? 1 : 2;
    if (place)
        *place = stored_ok ? 0 : n >= 0 && n < FACTORY ? 1 : 2;
    return origin;
}

int gp_presets_read(int n, uint8_t *out, unsigned max)
{
    unsigned len;
    if (n < 0 || n >= PRESET_COUNT)
        return -1;
    const uint8_t *r = stored(n, &len);
    if (r && len > 4 && !wvp_decode(r, len, &work)) {
        if (len > max)
            return -1;
        memcpy(out, r, len);
        return (int)len;
    }
    unsaved(n, &work);
    return wvp_encode(&work, out, max);
}

int gp_presets_erase(int n)
{
    if (n < 0 || n >= PRESET_COUNT || !writable)
        return -1;
    return wvs_put(WVS_PRESET, n, "", 0) ? -1 : 0;
}

int gp_presets_edited(uint8_t *out, unsigned max)
{
    char name[PRESET_NAME_LEN + 1];
    gp_presets_name(gp_state.preset, name);
    snapshot(&work, name);
    return wvp_encode(&work, out, max);
}

void gp_presets_name(int n, char out[PRESET_NAME_LEN + 1])
{
    unsigned len;
    const uint8_t *r = stored(n, &len);
    if (r && !wvp_name(r, len, out))
        return;
    const char *from = n < FACTORY ? factory[n].name : T(MSG_MENU_LOOP_EMPTY);
    int i = 0;
    for (; i < PRESET_NAME_LEN && from[i]; i++)
        out[i] = from[i];
    out[i] = 0;
}

static void view_start(struct gp_preset_view *v)
{
    memset(v, 0, sizeof *v);
    for (int m = 0; m < GP_MENUS; m++) {
        v->id[m] = GP_NO_EFFECT;
        v->knob[m][0] = 100.0f;
    }
}

/* the menus not in the chain go last */
static void view_end(struct gp_preset_view *v, int n, unsigned seen)
{
    for (int m = 0; m < GP_MENUS; m++)
        if (!(seen >> m & 1))
            v->order[n++] = (uint8_t)m;
}

void gp_app_playing(struct gp_preset_view *v)
{
    unsigned seen = 0;
    int n = 0;
    view_start(v);
    uint8_t path[GP_BLOCKS];
    int blocks = gp_app_by_block(), count = blocks ? gp_app_path(path) : GP_PLACES;
    for (int place = 0; place < count; place++) {
        int b = blocks ? path[place] : (int)gp_state.chain[place], m = b < 0 ? -1 : gp_fx_menu(b);
        if (m < 0 || !gp_fx_models(b))
            continue;
        int i = blocks ? b : m;                 /* by block, or the first of its menu */
        if (seen >> i & 1)
            continue;
        seen |= 1u << i;
        v->order[n++] = (uint8_t)i;
        v->on[i] = gp_state.on[b] != 0;
        v->id[i] = m == GP_MENU_CAB ? gp_fx_cab_id(gp_fx_model(b)) : gp_fx_model_id(b, gp_fx_model(b));
        gp_fx_knobs(b, v->knob[i]);
    }
    view_end(v, n, seen);
}

/* a preset's cabinet in this list: its index, but for a user IR of the original's presets (preset-converter.py names
   User IR k + 1 as 0x101 + k), which is found by its id */
static int cab_index(const struct preset_slot *s)
{
    if (s->id > 0x100 && s->id <= 0x114)
        for (int i = 0; gp_fx_cab_id(i); i++)
            if (gp_fx_cab_id(i) == 0x0a100000u + s->id - 0x101)
                return i;
    return s->index;
}

void gp_presets_view(int n, struct gp_preset_view *v)
{
    if (n == gp_state.preset) {
        gp_app_playing(v);
        v->bpm = (int)gp_state.bpm;
        gp_presets_name(n, v->name);
        return;
    }
    unsigned len, seen = 0;
    int at = 0;
    const uint8_t *r = stored(n, &len);
    if (!r || wvp_decode(r, len, &looked))
        unsaved(n, &looked);
    view_start(v);
    v->bpm = looked.bpm >= GP_BPM_MIN && looked.bpm <= GP_BPM_MAX ? looked.bpm : 120;
    memcpy(v->name, looked.name, PRESET_NAME_LEN);
    for (int k = 0; k < looked.count; k++) {
        int b = looked.order[k];
        if (b < 0 || b >= GP_BLOCKS)
            continue;
        const struct preset_slot *s = &looked.slot[b];
        int m = s->menu;
        if (m < 0 || m >= GP_MENUS || m == GP_MENU_NS || seen >> m & 1)
            continue;
        seen |= 1u << m;
        v->order[at++] = (uint8_t)m;
        v->on[m] = s->on != 0;
        v->id[m] = m == GP_MENU_CAB ? gp_fx_cab_id(cab_index(s)) : s->id;
        memcpy(v->knob[m], s->knobs, sizeof v->knob[m]);
    }
    view_end(v, at, seen);
}

/* the model of the slot: by its id; the saved index where two share it or it is gone */
static int model_of(int b, const struct preset_slot *s)
{
    int n = gp_fx_models(b);
    if (gp_fx_menu(b) == GP_MENU_CAB && cab_index(s) < n)
        return cab_index(s);
    if (s->index >= 0 && s->index < n && gp_fx_model_id(b, s->index) == s->id)
        return s->index;
    for (int i = 0; i < n; i++)
        if (gp_fx_model_id(b, i) == s->id)
            return i;
    return gp_fx_model(b);
}

/* each block of the menu asked for (-1: none). Those that stay as they are keep their effect running; should the
   memory left between them not do, all are loaded again, in the order of the chain */
static void blocks_become(const int8_t want[GP_BLOCKS])
{
    int failed = 0;
    for (int b = 0; b < GP_BLOCKS; b++)
        if (gp_fx_menu(b) != want[b])
            gp_fx_assign(b, -1);
    for (int b = 0; b < GP_BLOCKS; b++)
        failed |= gp_fx_assign(b, want[b]);
    if (!failed)
        return;
    for (int b = 0; b < GP_BLOCKS; b++)
        gp_fx_assign(b, -1);
    for (int place = 0; place < GP_PLACES; place++) {
        int b = gp_state.chain[place];
        if (b >= 0 && gp_fx_assign(b, want[b]))
            gp_state.chain[place] = -1;             /* a preset from elsewhere: more than the memory holds */
    }
}

/* the first block of the chain of `menu`, as a footswitch bit */
static int bit_of(int menu)
{
    for (int place = 0; place < GP_PLACES; place++) {
        int b = gp_state.chain[place];
        if (b >= 0 && gp_fx_menu(b) == menu)
            return 1 << b;
    }
    return 0;
}

void gp_presets_recall(int n)
{
    unsigned len;
    const uint8_t *r = stored(n, &len);
    if (!r || wvp_decode(r, len, &work))
        unsaved(n, &work);
    gp_midi_take(&gp_links_preset, &work.controls);
    gp_state.bpm = work.bpm >= GP_BPM_MIN && work.bpm <= GP_BPM_MAX ? work.bpm : 120;
    gp_fx_tempo((int)gp_state.bpm);
    route_take(&work.route);
    for (int place = 0; place < GP_PLACES; place++)
        gp_state.chain[place] = -1;
    for (int k = 0; k < work.count; k++) {
        int b = work.order[k];
        if (b < 0 || b >= GP_BLOCKS)
            continue;
        int place = work.route.cell[b];
        if (place < 0 || place >= GP_PLACES || gp_state.chain[place] >= 0)
            place = k;
        gp_state.chain[place] = b;
    }
    int8_t want[GP_BLOCKS];
    for (int b = 0; b < GP_BLOCKS; b++) {
        int in = 0;
        for (int place = 0; place < GP_PLACES; place++)
            in |= gp_state.chain[place] == b;
        int menu = work.slot[b].menu;       /* none stored (a preset from the computer): the block of its number */
        want[b] = !in ? -1 : menu >= 0 && menu < GP_MENUS ? menu : b;
    }
    blocks_become(want);
    for (int b = 0; b < GP_BLOCKS; b++) {
        const struct preset_slot *s = &work.slot[b];
        int used = s->menu >= 0 && s->menu == gp_fx_menu(b);
        gp_state.on[b] = used && s->on;
        gp_fx_enable(b, gp_state.on[b]);
        if (!used || !gp_fx_models(b))
            continue;
        int m = model_of(b, s);
        if (m != gp_fx_model(b))
            gp_fx_load(b, m);
        gp_fx_set_knobs(b, s->knobs);
    }
    for (int foot = 0; foot < 2; foot++) {
        gp_state.stomp_blocks[foot] = 0;
        for (int b = 0; b < GP_BLOCKS; b++)
            gp_state.stomp_blocks[foot] |= (work.ctrl[foot][b] != 0) << b;
    }
    if (!gp_state.stomp_blocks[0] && !gp_state.stomp_blocks[1]) {      /* none given: drive and delay */
        gp_state.stomp_blocks[0] = bit_of(GP_MENU_DST);       /* as the original's factory preset 001 */
        gp_state.stomp_blocks[1] = bit_of(GP_MENU_DLY);
    }
    gp_state.sel = work.qk_target[0];
    scenes = work.scenes;
    chosen = 0;
    gp_state.scene = scenes.active;
}

/* erased (but for a sector header cut short by a power loss), waveod's log, or the record store of an earlier
   build of this firmware (s5: its header, its data sectors in use and superseded; wvs_put takes them over one by one,
   so the header may be gone while others remain): anything else is somebody else's */
static int ours(void)
{
    for (uint32_t at = 0; at < GP_STORE_SIZE; at += FLASH_SECTOR_SIZE) {
        const uint8_t *p = flash_ptr(GP_STORE_AT + at, FLASH_SECTOR_SIZE);
        if (!p)
            return 0;
        if (rd32(p) == 0x31535657u || rd16(p) == 0x8f9a || rd16(p) == 0x8e8a || rd16(p) == 0x8e80)
            continue;
        for (uint32_t i = 16; i < FLASH_SECTOR_SIZE; i++)
            if (p[i] != 0xff)
                return 0;
    }
    return 1;
}

void gp_presets_init(void)
{
    for (int b = 0; b < GP_BLOCKS; b++)
        gp_state.on[b] = 0;
    int8_t want[GP_BLOCKS];
    for (int b = 0; b < GP_BLOCKS; b++)
        want[b] = -1;
    for (int place = 0; place < GP_PLACES; place++) {
        gp_state.chain[place] = start_chain[place];
        if (start_chain[place] >= 0)
            want[start_chain[place]] = start_chain[place];
    }
    blocks_become(want);
    gp_state.sel = 2;
    gp_state.scene = 0;
    preset_clear(&work, "");
    route_take(&work.route);            /* waveod's defaults, not zeros: a level of 0 would mute a lane */
    snapshot(&base, T(MSG_MENU_LOOP_EMPTY));
    wvs_open();
    writable = ours();
    gp_presets_midi_load();
    gp_presets_eq_load();
}
