#include "engine/blocks.h"
#include "engine/cabir.h"
#include "nam/capture.h"
#ifdef WAVEOD_DESKTOP
#include "platform/desktop/desktop.h"    /* the VFX installed, blocks too */
#endif

_Static_assert(WVFX_VOL == MENU_VOL && WVFX_CAB == MENU_CAB && WVFX_IR == MENU_IR && WVFX_DLY == MENU_DLY,
               "sdk/wvfx.h menus follow fw/library.h");
_Static_assert(WVFX_KNOBS == 15 && WVFX_MAX_PARAMS == LIB_MAX_PARAMS, "sdk/wvfx.h knobs follow the presets");

extern const struct wvfx_desc cabir_block;          /* engine/cabir_block.c */
extern const struct wvfx_desc stereo_util_block;    /* blocks/stereo_util.c */
extern const struct wvfx_desc gate_sc_block;        /* blocks/gate_sc.c */
extern const struct wvfx_desc comp_sc_block;        /* blocks/comp_sc.c */
extern const struct wvfx_desc auto_swell_block;     /* blocks/auto_swell.c */
extern const struct wvfx_desc nam_block;            /* engine/nam_block.c */
extern const struct wvfx_desc fx_loop_block;        /* blocks/fx_loop.c */
extern const struct wvfx_desc fx_send_block;
extern const struct wvfx_desc fx_return_block;
#ifdef WAVEOD_DESKTOP
/* the blocks the pedal takes as modules of waveod's library (blocks/{name}.c built for its ARM): a PC cannot run
   those, so waveod-desktop has them built in */
extern const struct wvfx_desc dark_muff_block;
extern const struct wvfx_desc dark_muff_lite_block;
extern const struct wvfx_desc green_drive_block;
extern const struct wvfx_desc rodent_dist_block;
extern const struct wvfx_desc round_fuzz_block;
extern const struct wvfx_desc treble_boost_block;
extern const struct wvfx_desc chorus_block;
extern const struct wvfx_desc flanger_block;
extern const struct wvfx_desc phaser_block;
extern const struct wvfx_desc rotary_block;
extern const struct wvfx_desc vibe_block;
extern const struct wvfx_desc tremolo_block;
extern const struct wvfx_desc delay_block;
extern const struct wvfx_desc reverb_block;
extern const struct wvfx_desc plate_block;
extern const struct wvfx_desc spring_block;
extern const struct wvfx_desc synth_block;
extern const struct wvfx_desc pitch_pedal_block;
extern const struct wvfx_desc scale_harmony_block;
extern const struct wvfx_desc poly_shift_block;
extern const struct wvfx_desc poly_octave_block;
extern const struct wvfx_desc poly_harmony_block;
extern const struct wvfx_desc poly_organ_block;
extern const struct wvfx_desc poly_synth_block;
extern const struct wvfx_desc vol_volume_block;
/* and the original's effects as ported to C (the folders of blocks, docs/stock_port.md): what its factory presets name */
#define STOCK(id, block) extern const struct wvfx_desc block;
#include "platform/desktop/stock_blocks.h"
#undef STOCK
#endif
extern const struct wvfx_desc usb_loop_block;
extern const struct wvfx_desc usb_send_block;
extern const struct wvfx_desc usb_return_block;

static const struct wvfx_desc *const builtins[] = {
    &cabir_block,
    &nam_block,
    &stereo_util_block,
    &gate_sc_block,
    &comp_sc_block,
    &auto_swell_block,
    &fx_loop_block,
    &fx_send_block,
    &fx_return_block,
#ifdef WAVEOD_DESKTOP
    &dark_muff_block,
    &dark_muff_lite_block,
    &green_drive_block,
    &rodent_dist_block,
    &round_fuzz_block,
    &treble_boost_block,
    &chorus_block,
    &flanger_block,
    &phaser_block,
    &rotary_block,
    &vibe_block,
    &tremolo_block,
    &delay_block,
    &reverb_block,
    &plate_block,
    &spring_block,
    &synth_block,
    &pitch_pedal_block,
    &scale_harmony_block,
    &poly_shift_block,
    &poly_octave_block,
    &poly_harmony_block,
    &poly_organ_block,
    &poly_synth_block,
    &vol_volume_block,
#define STOCK(id, block) &block,
#include "platform/desktop/stock_blocks.h"
#undef STOCK
#endif
    &usb_loop_block,
    &usb_send_block,
    &usb_return_block,
};

#define BUILTINS ((int)(sizeof builtins / sizeof builtins[0]))

#ifdef WAVEOD_DESKTOP
/* the ones that do not count on 44.1 kHz: at 48 kHz the others are not there, and a preset shows them missing */
static const struct wvfx_desc *const at48[] = {
    &cabir_block, &nam_block, &fx_loop_block, &fx_send_block, &fx_return_block, &vol_volume_block,
};
static const struct wvfx_desc *const *own(void) { return desktop_rate == 48000 ? at48 : builtins; }
static int nown(void) { return desktop_rate == 48000 ? (int)(sizeof at48 / sizeof at48[0]) : BUILTINS; }
#else
static const struct wvfx_desc *const *own(void) { return builtins; }
static int nown(void) { return BUILTINS; }
#endif

#ifdef WAVEOD_DESKTOP
uint32_t desktop_stock_id(uint32_t id)
{
    static const struct { uint32_t id; const struct wvfx_desc *block; } stock[] = {
#define STOCK(id, block) { id, &block },
#include "platform/desktop/stock_blocks.h"
#undef STOCK
        { 0x06000003u, &vol_volume_block },
    };
    for (unsigned i = 0; i < sizeof stock / sizeof stock[0]; i++)
        if (stock[i].id == id)
            return stock[i].block->id;
    return id;
}
#endif

int blocks_builtin_count(void)
{
#ifdef WAVEOD_DESKTOP
    return nown() + desktop_vfx_count();
#else
    return nown();
#endif
}

const struct wvfx_desc *blocks_builtin(int i)
{
#ifdef WAVEOD_DESKTOP
    if (i >= nown())
        return desktop_vfx_block(i - nown());
#endif
    return i >= 0 && i < nown() ? own()[i] : 0;
}

static int listed(const struct wvfx_desc *d, int menu)
{
    return d->menu == menu && !(d->flags & (WVFX_ENGINE | WVFX_REPLACE));
}

int blocks_count(int menu)
{
    int n = 0;
    for (int i = 0; i < blocks_builtin_count(); i++)
        n += listed(blocks_builtin(i), menu);
    return n;
}

const struct wvfx_desc *blocks_at(int menu, int i)
{
    for (int k = 0; k < blocks_builtin_count(); k++)
        if (listed(blocks_builtin(k), menu) && i-- == 0)
            return blocks_builtin(k);
    return 0;
}

int blocks_find(int menu, uint32_t id)
{
    int n = 0;
    for (int k = 0; k < blocks_builtin_count(); k++) {
        if (!listed(blocks_builtin(k), menu))
            continue;
        if (blocks_builtin(k)->id == id)
            return n;
        n++;
    }
    return -1;
}

const struct wvfx_desc *blocks_engine(int menu, int any)
{
    if (menu != MENU_CAB && menu != MENU_IR)        /* the only engine block: Cab and User IR */
        return 0;
    return any || cabir_in_use() ? &cabir_block : 0;
}

const struct wvfx_desc *blocks_replacement(int menu)
{
    for (int k = 0; k < nown(); k++)
        if (own()[k]->menu == menu && (own()[k]->flags & WVFX_REPLACE))
            return own()[k];
    return 0;
}

const struct wvfx_desc *blocks_clone_engine(const void *data, uint32_t size)
{
    return nam_capture_is(data, size) ? &nam_block : 0;
}

int blocks_param(const struct wvfx_desc *d, int k, struct lib_param *out)
{
    if (!d || k < 0 || k >= d->nparams)
        return -1;
    const struct wvfx_param *p = &d->params[k];
    out->name = p->name;
    out->min = p->min;
    out->max = p->max;
    out->step = p->step;
    out->def = p->def;
    out->idx = p->knob;
    out->f1 = 0;
    out->f2 = p->sync;
    out->f3 = p->format ? p->format : 0xFF;    /* the original's 0 is a list: a code no table has = a number */
    out->options = p->options;
    out->unit = p->unit;
    return 0;
}
