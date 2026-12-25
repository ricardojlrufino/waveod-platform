/*
 * AMP UK 800 of the GP-150 V1.1.1, as the QME-200's amps/brit800.c. The gain stage and the tone stack are generated
 * from the assembly (ukx_gen.h). The glides wait while it is bypassed.
 */
#include "uk.h"
#include "uk50jp_data.h"
#include "ukx_gen.h"

enum { K_GAIN, K_PRESENCE, K_VOLUME, K_BASS, K_MIDDLE, K_TREBLE };

struct knobs { float gain, presence, volume, bass, middle, treble; };

struct uk800 {
    float gain, volume, treble;                 /* glided (gain = the taper x 0.99) */
    float bass, middle, presence;               /* the last ones the filters were computed for */
    struct sos pres_c;
    struct sos_state pre1, pre2, pre_eq, pres;
    struct stage s1;
    struct tone3 gain_s, tone;
};

static const struct sos PRE1_800 = { 4.2770586f, -8.406497f, 4.13072109f, 1.0f, -1.92004335f, 0.921685696f };
static const struct sos PRE2_800 = { 8.406497f, 8.38682747f, 1.36023068f, 1.0f, 0.928139329f, 0.110984206f };
static const struct sos PRE_EQ = { 1.00388026f, -1.98965275f, 0.98597157f, 1.0f, -1.98965275f, 0.989851773f };

static struct knobs read_knobs(const float *k)
{
    return (struct knobs){
        .gain = POW2_TAPER[point(k[K_GAIN])] * 0.99f, .presence = POW2_TAPER[point(k[K_PRESENCE])],
        .volume = k[K_VOLUME] * 0.01f, .bass = POW2_TAPER[point(k[K_BASS])], .middle = k[K_MIDDLE] * 0.01f,
        .treble = k[K_TREBLE] * 0.01f,
    };
}

static void set_presence(struct uk800 *s)
{
    const float e = st_exp2f(s->presence * 0.249144614f), p = e * 1.60987628f, q = 1.60987628f / e;
    s->pres_c = (struct sos){ p + 1.0f, -0.517638147f, 1.0f - p, q + 1.0f, -0.517638147f, 1.0f - q };
}

static void init(void *state, const float *k)
{
    struct uk800 *s = state;
    const struct knobs t = read_knobs(k);
    *s = (struct uk800){ 0 };
    s->gain = t.gain;
    s->presence = t.presence;
    s->volume = t.volume;
    s->bass = t.bass;
    s->middle = t.middle;
    s->treble = t.treble;
    gain_set_800(&s->gain_s, s->gain, 0.0f, 0.0f);
    tone_set_800(&s->tone, s->bass, s->middle, s->treble);
    set_presence(s);
}

static void process(void *state, float *p, int frames, const float *knobs, int enabled)
{
    struct uk800 *s = state;
    const struct knobs t = read_knobs(knobs);
    float x[GP150_FRAMES];
    const int n = frames <= GP150_FRAMES ? frames : GP150_FRAMES;
    if (!enabled || n <= 0)
        return;
    if (s->presence != t.presence) {
        s->presence = t.presence;
        set_presence(s);
    }
    for (int i = 0; i < n; i++)
        x[i] = p[2 * i];
    sos_block(&PRE1_800, &s->pre1, x, n);
    sos_block(&PRE2_800, &s->pre2, x, n);
    for (int i = 0; i < n; i++) {
        s->gain = st_glide(s->gain, t.gain);
        if (s->gain != t.gain)
            gain_set_800(&s->gain_s, s->gain, 0.0f, 0.0f);
        x[i] = tone3_run_std(&s->gain_s, x[i]);
    }
    sos_block_div(&PRE_EQ, &s->pre_eq, x, n);
    {
        float buf[STAGE_BLOCK_PTS];
        STAGE_BLOCK_POINTS(&s->s1, x, n, buf, clip_pow2(v, 2.5f, 3.0f, 0.0146484375f, 0.0146484375f));
        stage_block_fir(&s->s1, buf, x, n);
    }
    for (int i = 0; i < n; i++) {
        s->volume = st_glide(s->volume, t.volume);
        s->treble = st_glide(s->treble, t.treble);
        if (s->bass != t.bass || s->middle != t.middle || s->treble != t.treble) {
            s->bass = t.bass;
            s->middle = t.middle;
            tone_set_800(&s->tone, s->bass, s->middle, s->treble);
        }
        x[i] = tone3_run_b1b0(&s->tone, x[i] * 0.65f) * s->volume;
    }
    for (int i = 0; i < n; i++)
        p[2 * i] = p[2 * i + 1] = sos_run_div(&s->pres_c, &s->pres, x[i]) * 0.7225f;
}

const struct gp150_fx gp150_uk800 = { 0x07000035u, "UK 800", sizeof(struct uk800), init, process };
