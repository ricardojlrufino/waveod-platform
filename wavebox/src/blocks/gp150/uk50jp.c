/*
 * AMP UK 50JP of the GP-150 V1.1.1, its output bit for bit (tools/wavebox/native/). The same circuit as the QME-200's
 * Brit 50JP (amps/brit50jp.c), with the coefficients, FIR taps and tapers this module has for 48 kHz, its gain
 * stages' coefficients in double and its own tone stack formulas. Built with -ffp-contract=off: every fused product
 * is written as one (st_fma), the others round.
 *
 * The data is generated from the module: uk50jp_data.h (Init), uk50jp_tone.h (the tone stack's assembly).
 */
#include "uk.h"
#include "uk50jp_data.h"
#include "uk50jp_tone.h"

enum { K_GAIN1, K_PRESENCE, K_VOLUME, K_BASS, K_MIDDLE, K_TREBLE, K_GAIN2 };

struct knobs { float gain1, gain2, presence, volume, bass, middle, treble; };

struct uk50jp {
    float gain1, gain2, volume, middle, treble; /* glided */
    float bass, presence;                       /* the last ones the filters were computed for */
    struct fos nrm_gain_c;
    struct sos brt_gain_c, pres_c;
    struct sos_state nrm_pre1, nrm_pre2, nrm_lowpass, brt_pre1, brt_pre2, brt_gain_s, brt_eq1, brt_eq2;
    struct sos_state pres, power[6];
    struct fos_state nrm_gain_s;
    struct stage s1, s2;
    struct tone3 tone;
};

static struct knobs read_knobs(const float *k)
{
    return (struct knobs){
        .gain1 = GAIN_TAPER[point(k[K_GAIN1])] * 0.5f, .gain2 = GAIN_TAPER[point(k[K_GAIN2])],
        .presence = POW2_TAPER[point(k[K_PRESENCE])], .volume = k[K_VOLUME] * 0.01f,
        .bass = POW2_TAPER[point(k[K_BASS])], .middle = k[K_MIDDLE] * 0.01f, .treble = k[K_TREBLE] * 0.01f,
    };
}

static void set_nrm_gain(struct uk50jp *s)
{
    const double g = s->gain1;
    s->nrm_gain_c = (struct fos){ (float)(g * 0.9995267610065639), (float)(g * -0.9995267610065639), -0.9990535f };
}

static void set_brt_gain(struct uk50jp *s)
{
    const double g = s->gain2;
    s->brt_gain_c = (struct sos){ (float)(g * 0.9952873806479687), (float)(g * -1.900935002398848),
                                  (float)(g * 0.9056477065325083), 1.0f, -1.9005111f, 0.9013597f };
}

static void set_presence(struct uk50jp *s)
{
    const float e = st_exp2f(s->presence * 0.522373199f);
    const float p = e * 1.52062082f, q = 1.52062082f / e;
    s->pres_c = (struct sos){ p + 1.0f, 0.26105267f, 1.0f - p, q + 1.0f, 0.26105267f, 1.0f - q };
}

static void init(void *state, const float *k)
{
    struct uk50jp *s = state;
    const struct knobs t = read_knobs(k);
    *s = (struct uk50jp){ 0 };
    s->gain1 = t.gain1;
    s->gain2 = t.gain2;
    s->presence = t.presence;
    s->volume = t.volume;
    s->bass = t.bass;
    s->middle = t.middle;
    s->treble = t.treble;
    set_nrm_gain(s);
    set_brt_gain(s);
    tone_set(&s->tone, s->bass, s->middle, s->treble);
    set_presence(s);
}

static void process(void *state, float *p, int frames, const float *knobs, int enabled)
{
    struct uk50jp *s = state;
    const struct knobs t = read_knobs(knobs);
    float x[GP150_FRAMES], y[GP150_FRAMES];
    const int n = frames <= GP150_FRAMES ? frames : GP150_FRAMES;
    if (!enabled || n <= 0) {
        for (int i = 0; i < n; i++) {
            s->gain1 = st_glide(s->gain1, t.gain1);
            s->gain2 = st_glide(s->gain2, t.gain2);
            s->volume = st_glide(s->volume, t.volume);
            s->middle = st_glide(s->middle, t.middle);
            s->treble = st_glide(s->treble, t.treble);
        }
        return;
    }
    s->volume = t.volume;
    if (s->presence != t.presence) {
        s->presence = t.presence;
        set_presence(s);
    }
    for (int i = 0; i < n; i++)
        x[i] = y[i] = p[2 * i];
    sos_block(&NRM_PRE1, &s->nrm_pre1, y, n);
    sos_block(&NRM_PRE2, &s->nrm_pre2, y, n);
    for (int i = 0; i < n; i++) {
        s->gain1 = st_glide(s->gain1, t.gain1);
        if (s->gain1 != t.gain1)
            set_nrm_gain(s);
        y[i] = fos_run(&s->nrm_gain_c, &s->nrm_gain_s, y[i] * 0.15f);
    }
    sos_block_div(&NRM_LOWPASS, &s->nrm_lowpass, y, n);
    sos_block(&BRT_PRE1, &s->brt_pre1, x, n);
    sos_block(&BRT_PRE2, &s->brt_pre2, x, n);
    for (int i = 0; i < n; i++) {
        s->gain2 = st_glide(s->gain2, t.gain2);
        if (s->gain2 != t.gain2)
            set_brt_gain(s);
        x[i] = sos_run(&s->brt_gain_c, &s->brt_gain_s, x[i] * 0.15f);
    }
    sos_block_div(&BRT_EQ1, &s->brt_eq1, x, n);
    sos_block_div(&BRT_EQ2, &s->brt_eq2, x, n);
    for (int i = 0; i < n; i++)
        y[i] = x[i] + y[i];
    stage_exp_block(&s->s1, y, n, 50.0f, 0.3f);
    for (int i = 0; i < n; i++) {
        s->middle = st_glide(s->middle, t.middle);
        s->treble = st_glide(s->treble, t.treble);
        if (s->treble != t.treble || s->bass != t.bass || s->middle != t.middle) {
            s->bass = t.bass;
            tone_set(&s->tone, s->bass, s->middle, s->treble);
        }
        y[i] = tone3_run_b1b0(&s->tone, y[i] * 0.02f);
    }
    stage_pow_block(&s->s2, y, n, 2.0f, 0.024414062f);
    for (int i = 0; i < n; i++)
        y[i] = sos_run_div_b1(&s->pres_c, &s->pres, y[i]);
    for (int j = 0; j < 6; j++)
        sos_block(&POWER[j], &s->power[j], y, n);
    for (int i = 0; i < n; i++)
        p[2 * i] = p[2 * i + 1] = y[i] * 0.64511997f * s->volume;
}

const struct gp150_fx gp150_uk50jp = { 0x0700002fu, "UK 50JP", sizeof(struct uk50jp), init, process };
