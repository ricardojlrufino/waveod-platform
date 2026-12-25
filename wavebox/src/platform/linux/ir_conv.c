/*
 * The CAB menu of wavebox (the engine "vfx-arm64"): the factory's cabinets and the user IRs ir.c read (NN-name.wav,
 * 48 kHz), through the engine the pedal runs them with (engine/cabir.h: 1024 samples, the left input on both outputs,
 * VOLUME, LOW CUT and HIGH CUT on the same knobs). Each gets a library entry made here, as nam_block.c does for the
 * captures, so the panel lists it under CAB with no change there. The factory's come first, in their order: a preset
 * names factory cabinet k as model k.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine/cabir.h"
#include "fw/bytes.h"
#include "linux.h"
#include "ui/gp150/gp_model.h"

#define BLOCK   64                      /* fx.h's FX_FRAMES */
#define ENTRY   256
#define META    0x34
#define PARAMS  (META + 0x18)
#define TEXT    (PARAMS + 3 * 24)
#define COST    8                       /* of the chain's 100 */
#define CAB_ID  0x0a100000u             /* the original's id of User IR 1: the slot NN is NN - 1 above it */
#define MODELS  (35 + 20)

static uint8_t entries[MODELS][ENTRY];
static int count, factory;
static struct cabir *running[GP_BLOCKS];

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

static uint32_t text(uint8_t *e, uint32_t *at, const char *s, int max)
{
    uint32_t start = *at;
    for (int i = 0; i < max && s[i]; i++)
        e[(*at)++] = (uint8_t)s[i];
    e[(*at)++] = 0;
    return start;
}

static void make_entry(uint8_t *e, uint32_t id, const char *name, const char *type)
{
    static const struct { const char *name; float min, max, def; uint8_t knob; } params[3] = {
        { "Volume", 0.0f, 100.0f, 50.0f, CABIR_KNOB_VOLUME },
        { "Low Cut", 19.0f, 2000.0f, 19.0f, CABIR_KNOB_LOW_CUT },
        { "High Cut", 2000.0f, 20001.0f, 20001.0f, CABIR_KNOB_HIGH_CUT },
    };
    uint32_t at = TEXT;
    memset(e, 0, ENTRY);
    put32(e + 4, ENTRY);
    put32(e + 0x24, 0xffaa55aau);
    put32(e + META, id);
    put32(e + META + 4, text(e, &at, name, 16));
    put32(e + META + 8, text(e, &at, type, 8));
    put32(e + META + 0x0c, 0xffffffffu);
    put16(e + META + 0x10, COST);
    put16(e + META + 0x12, 3);
    put32(e + META + 0x14, PARAMS);
    for (int k = 0; k < 3; k++) {
        uint8_t *p = e + PARAMS + 24 * k;
        put32(p, text(e, &at, params[k].name, 8));
        put_float(p + 4, params[k].min);
        put_float(p + 8, params[k].max);
        put_float(p + 12, 1.0f);
        put_float(p + 16, params[k].def);
        p[20] = params[k].knob;
    }
}

/* the entries of what ir_scan found; call after it */
void irc_setup(void)
{
    factory = ir_factory_count() < 35 ? ir_factory_count() : 35;
    for (count = 0; count < factory; count++)
        make_entry(entries[count], ir_factory_id(count), ir_factory_name(count), "Cab");
    for (int i = 0; i < ir_count() && i < 20; i++, count++)
        make_entry(entries[count], CAB_ID + (uint32_t)ir_slot(i) - 1u, ir_name(i), "User IR");
}

const uint8_t *irc_entry(int i) { return i >= 0 && i < count ? entries[i] : 0; }

static int index_of(const uint8_t *entry)
{
    for (int i = 0; i < count; i++)
        if (entry == entries[i])
            return i;
    return -1;
}

int irc_is(const uint8_t *entry) { return index_of(entry) >= 0; }

void irc_unload(int b)
{
    struct cabir *c = running[b];
    running[b] = 0;
    free(c);                            /* the audio left the block alone (a64_fx.c unload: audio_sync) */
}

/* the knobs the engine starts from are set by the first block: the ramp goes from the default's level to the preset's */
int irc_load(int b, const uint8_t *entry)
{
    static const float start[GP_KNOBS] = {
        [CABIR_KNOB_VOLUME] = 50.0f, [CABIR_KNOB_LOW_CUT] = 19.0f, [CABIR_KNOB_HIGH_CUT] = 20001.0f,
    };
    int i = index_of(entry);
    irc_unload(b);
    if (i < 0)
        return 0;
    struct cabir *c = aligned_alloc(16, (sizeof *c + 15) & ~15u);
    if (!c)
        return 0;
    memset(c, 0, sizeof *c);
    cabir_init(c, start, i < factory ? ir_factory_samples(i) : ir_samples(i - factory), BLOCK);
    running[b] = c;
    return 1;
}

void irc_process(int b, float *io, const float *knobs, int enabled)
{
    struct cabir *c = running[b];
    if (c)
        cabir_process(c, io, BLOCK, knobs, enabled);
}
