/*
 * AMP UK 900 of the GP-150 V1.1.1, as the QME-200's amps/brit900.c (the same 8x clipper and fixed sections). The tone
 * stack is generated from the assembly (uk900_gen.h). The glides wait while it is bypassed.
 */
#include "uk.h"
#include "uk900_data.h"
#include "uk900_gen.h"

enum { K_GAIN, K_PRESENCE, K_VOLUME, K_BASS, K_MIDDLE, K_TREBLE };

struct knobs { float gain, presence, volume, bass, middle, treble; };

struct uk900 {
    float gain, volume, bass, middle, treble;   /* glided */
    float presence;                             /* the last one the filter was computed for */
    struct sos pres_c;
    struct sos_state pre, pres;
    struct os8 nl;
    struct tone3 eq, tone;
};

static const struct sos PRE_900 = { 4.68622398f, -1.54709113f, -3.10645366f, 1.0f, -1.54709113f, 0.579770446f };

static int point255(float knob)
{
    int i = (int)(knob * 2.54999995f);
    return i < 0 ? 0 : i > 255 ? 255 : i;
}

static struct knobs read_knobs(const float *k)
{
    return (struct knobs){
        .gain = A900_TAPER[point255(k[K_GAIN])], .presence = 1.0f - C900_TAPER[point255(k[K_PRESENCE])],
        .volume = A900_TAPER[point255(k[K_VOLUME])], .bass = A900_TAPER[point255(k[K_BASS])],
        .middle = 1.0f - B900_TAPER[point255(k[K_MIDDLE])], .treble = 1.0f - B900_TAPER[point255(k[K_TREBLE])],
    };
}

static void set_presence(struct uk900 *s)
{
    const double p = s->presence, a = p * 12856320.228675522, b = p * 25712640.45952282;
    const double k = p * 0.0005429436842247543;
    const double a0 = st_fmad(p, -12863760.229573041, k + 13050268.014566898);
    const double a2 = st_fmad(p, -12856320.229218466, st_fmad(p, 7440.000354575521, k + 12938908.003693245));
    s->pres_c = (struct sos){
        (float)(a + -13319040.230723288), (float)(26542080.472305454 - b), (float)(a + -13223040.230723288),
        (float)a0, (float)(b + -25989064.910243176), (float)a2,
    };
}

static float clip8(float v)
{
    return v * 7.5224f / (st_abs(v * 8.0f) + 0.1677f);
}

static void init(void *state, const float *k)
{
    struct uk900 *s = state;
    const struct knobs t = read_knobs(k);
    *s = (struct uk900){ 0 };
    s->gain = t.gain;
    s->presence = t.presence;
    s->volume = t.volume;
    s->bass = t.bass;
    s->middle = t.middle;
    s->treble = t.treble;
    s->eq = (struct tone3){ { 0.709520459f, -2.02807212f, 1.9294821f, -0.610930502f },
                            { 1.0f, -2.79242611f, 2.58737254f, -0.794943035f } };
    tone_set_900(&s->tone, s->bass, s->middle, s->treble);
    set_presence(s);
}

static void process(void *state, float *p, int frames, const float *knobs, int enabled)
{
    struct uk900 *s = state;
    const struct knobs t = read_knobs(knobs);
    float x[GP150_FRAMES];
    const int n = frames <= GP150_FRAMES ? frames : GP150_FRAMES;
    if (!enabled || n <= 0)
        return;
    if (s->presence != t.presence) {
        s->presence = t.presence;
        set_presence(s);
    }
    for (int i = 0; i < n; i++) {
        s->gain = st_glide(s->gain, t.gain);
        x[i] = s->gain * s->gain * 26.0f * p[2 * i];
    }
    sos_block(&PRE_900, &s->pre, x, n);
    os8_block(&s->nl, x, n, clip8);
    for (int i = 0; i < n; i++) {
        s->volume = st_glide(s->volume, t.volume);
        s->bass = st_glide(s->bass, t.bass);
        s->middle = st_glide(s->middle, t.middle);
        s->treble = st_glide(s->treble, t.treble);
        if (s->bass != t.bass || s->middle != t.middle || s->treble != t.treble)
            tone_set_900(&s->tone, s->bass, s->middle, s->treble);
        const float v = tone3_run_std(&s->tone, tone3_run_std(&s->eq, x[i]));
        p[2 * i] = p[2 * i + 1] = s->volume * 8.0f * sos_run_div(&s->pres_c, &s->pres, v);
    }
}

const struct gp150_fx gp150_uk900 = { 0x0700004eu, "UK 900", sizeof(struct uk900), init, process };
