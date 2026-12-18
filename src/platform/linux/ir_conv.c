/*
 * User IRs as models of the CAB menu in waveod-arm64 (the engine "vfx-arm64"): the WAVs ir.c read (NN-name.wav, 48 kHz)
 * are convolved here, 2048 taps at most, direct form (a block is 64 frames: 64 x 2048 products a channel, a few
 * tens of microseconds in NEON). Each gets a library entry made here, as nam_block.c does for the captures, so the
 * panel lists it under CAB with no change there. One knob, Level: -12..+12 dB at 0..100. The IR is scaled to unit
 * energy, so that its level is about that of the signal it is given.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __aarch64__
#include <arm_neon.h>
#endif
#include "fw/bytes.h"
#include "linux.h"
#include "ui/gp150/gp_model.h"

#define TAPS    2048
#define BLOCK   64                      /* fx.h's FX_FRAMES */
#define ENTRY   256
#define META    0x34
#define PARAMS  (META + 0x18)
#define TEXT    (PARAMS + 24)
#define COST    8                       /* of the chain's 100 */
#define CAB_ID  0x0a100000u             /* the original's id of User IR 1: the slot NN is NN - 1 above it */

static uint8_t entries[20][ENTRY];
static int count;

static struct run {
    int taps;
    float gain;
    float h[TAPS] __attribute__((aligned(16)));                 /* the response, last tap first */
    float x[2][TAPS + BLOCK] __attribute__((aligned(16)));      /* each channel: the last TAPS - 1 inputs, then the block */
} *running[GP_BLOCKS];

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

/* the entries of the IRs ir_scan found; call after it */
void irc_setup(void)
{
    count = ir_count() < 20 ? ir_count() : 20;
    for (int i = 0; i < count; i++) {
        uint8_t *e = entries[i];
        uint32_t at = TEXT;
        memset(e, 0, ENTRY);
        put32(e + 4, ENTRY);
        put32(e + 0x24, 0xffaa55aau);
        put32(e + META, CAB_ID + (uint32_t)ir_slot(i) - 1u);
        put32(e + META + 4, text(e, &at, ir_name(i), 16));
        put32(e + META + 8, text(e, &at, "User IR", 8));
        put32(e + META + 0x0c, 0xffffffffu);
        put16(e + META + 0x10, COST);
        put16(e + META + 0x12, 1);
        put32(e + META + 0x14, PARAMS);
        uint8_t *p = e + PARAMS;
        put32(p, text(e, &at, "Level", 8));
        put_float(p + 4, 0.0f);
        put_float(p + 8, 100.0f);
        put_float(p + 12, 1.0f);
        put_float(p + 16, 50.0f);
        p[20] = 0;
    }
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
    struct run *r = running[b];
    running[b] = 0;
    free(r);                            /* the audio left the block alone (a64_fx.c unload: audio_sync) */
}

int irc_load(int b, const uint8_t *entry)
{
    int i = index_of(entry);
    irc_unload(b);
    if (i < 0)
        return 0;
    const int32_t *w = ir_samples(i);
    struct run *r = aligned_alloc(16, (sizeof *r + 15) & ~15u);
    if (!r)
        return 0;
    memset(r, 0, sizeof *r);
    int n = TAPS;
    float peak = 0.0f, energy = 0.0f, x[TAPS];
    for (int k = 0; k < TAPS; k++) {
        x[k] = (float)w[k] / 8388608.0f;
        peak = fabsf(x[k]) > peak ? fabsf(x[k]) : peak;
    }
    while (n > 64 && fabsf(x[n - 1]) < peak * 1e-4f)        /* the tail of nothing */
        n--;
    n = (n + 3) & ~3;
    for (int k = 0; k < n; k++)
        energy += x[k] * x[k];
    float scale = energy > 1e-12f ? 1.0f / sqrtf(energy) : 1.0f;
    for (int k = 0; k < n; k++)
        r->h[k] = x[n - 1 - k] * scale;
    r->taps = n;
    r->gain = 1.0f;
    running[b] = r;
    return 1;
}

static void convolve(const struct run *r, float *x, float *out)
{
    for (int f = 0; f < BLOCK; f++) {
        const float *in = x + f + (TAPS - r->taps);        /* the last taps inputs up to this one */
#ifdef __aarch64__
        float32x4_t a0 = vdupq_n_f32(0), a1 = a0;
        for (int k = 0; k < r->taps; k += 8) {
            a0 = vfmaq_f32(a0, vld1q_f32(r->h + k), vld1q_f32(in + k));
            a1 = vfmaq_f32(a1, vld1q_f32(r->h + k + 4), vld1q_f32(in + k + 4));
        }
        out[f] = vaddvq_f32(vaddq_f32(a0, a1));
#else
        float s = 0.0f;
        for (int k = 0; k < r->taps; k++)
            s += r->h[k] * in[k];
        out[f] = s;
#endif
    }
}

void irc_process(int b, float *io, const float *knobs, int enabled)
{
    struct run *r = running[b];
    if (!enabled || !r)
        return;
    const float gain = powf(10.0f, (knobs[0] - 50.0f) * 0.24f / 20.0f);       /* -12 .. +12 dB */
    for (int c = 0; c < 2; c++) {
        float *x = r->x[c], y[BLOCK];
        memmove(x, x + BLOCK, (TAPS - 1) * sizeof *x);          /* the history moves back by a block */
        for (int f = 0; f < BLOCK; f++)
            x[TAPS - 1 + f] = io[2 * f + c];
        convolve(r, x, y);
        for (int f = 0; f < BLOCK; f++)
            io[2 * f + c] = isfinite(y[f]) ? y[f] * gain : 0.0f;
    }
}
