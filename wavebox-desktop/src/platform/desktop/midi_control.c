/*
 * The control changes as the GP-150 takes them (waveod-gp150's gp_app_cc): the preset's own links first, else the fixed
 * meaning. Left out: the footswitch mode (31) and the tuner (58), which need the pedal's screen and footswitches, and its
 * global links, which a PC does not have.
 */
#include "desktop.h"
#include "fw/presets.h"
#include "model/control.h"
#include "model/globals.h"
#include "model/rig.h"
#include "model/tempo.h"
#include "platform/time.h"

static struct rig *r;
static struct globals *g;

static int bpm_range(int bpm) { return bpm < 40 ? 40 : bpm > 300 ? 300 : bpm; }

static void step(int d)
{
    rig_load(r, (r->index + d + PRESET_COUNT) % PRESET_COUNT);
}

static void tap(void)
{
    static uint32_t at;
    const uint32_t now = time_ms(), dt = now - at;
    const int first = !at;
    at = now ? now : 1;
    if (!first && dt && 60000u / dt >= 30)      /* slower is a pause: this press starts a new count */
        tempo_set(r, g, bpm_range((int)(60000u / dt)), TEMPO_TAP);
}

/* a function or a scene of a preset's link */
static void run(void *ctx, const struct control *link)
{
    if (link->action == CA_SCENE) {
        int n = rig_scene_active(r);
        n = link->arg == SCENE_NEXT ? n + 1 : link->arg == SCENE_PREV ? n - 1 : link->arg;
        rig_scene(r, (n % SCENE_COUNT + SCENE_COUNT) % SCENE_COUNT);
        return;
    }
    if (link->action != CA_FN)
        return;
    const int fn = link->arg;
    if (fn == FSF_TAP)
        tap();
    else if (fn == FSF_PRESET_UP || fn == FSF_PRESET_DOWN)
        step(fn == FSF_PRESET_UP ? 1 : -1);
    else if (fn >= FSF_SLOT1 && fn <= FSF_SLOT12)
        rig_toggle(r, fn - FSF_SLOT1);
}

void desktop_midi_control(struct rig *rig, struct globals *globals, int cc, int value)
{
    r = rig;
    g = globals;
    if (CK_MIDI_CC_OK(cc) && control_count(r, CK_MIDI + cc, CM_ALL, 0, CA_NONE)) {
        control_midi(r, cc, value, run, 0);
        return;
    }
    if (cc >= 43 && cc <= 54) {                 /* the block at chain position 1-12 */
        const int pos = cc - 43;
        if (pos < r->preset.count) {
            const int slot = r->preset.order[pos];
            if (rig_slot_used(r, slot) && r->preset.slot[slot].on != (value >= 64))
                rig_toggle(r, slot);
        }
    } else if (cc == 24 || cc == 25) {
        step(cc == 25 ? 1 : -1);
    } else if (cc == 30) {
        if (value < SCENE_COUNT)
            rig_scene(r, value);
    } else if (cc == 69) {                      /* midi.c put CC 68 above the value */
        tempo_set(r, g, bpm_range(40 + value), TEMPO_TAP);
    } else if (cc == 70) {
        tap();
    }
}
