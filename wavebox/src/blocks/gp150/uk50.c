/*
 * AMP UK 50 and UK 50+ of the GP-150 V1.1.1: the normal and the bright channel of the UK 50JP (uk50jp.c, whose
 * pre-filters, EQ, power amp and tapers they share), as the QME-200's amps/brit50.c and brit50p.c. Their own: the
 * UK 50's low pass, gain stages and presence rounded their own ways, each its tone stack (generated from the
 * assembly: uk50_tone.h in single precision, uk50p_tone.h in double), Volume gliding before the presence.
 */
#include "uk.h"
#include "uk50jp_data.h"
#include "uk50_tone.h"
#include "uk50p_tone.h"

enum { K_GAIN, K_PRESENCE, K_VOLUME, K_BASS, K_MIDDLE, K_TREBLE };

struct knobs { float gain, presence, volume, bass, middle, treble; };

struct uk50 {
    float gain, volume, middle, treble;         /* glided */
    float bass, presence;                       /* the last ones the filters were computed for */
    struct fos gain_c;                          /* UK 50 */
    struct sos bright_c, pres_c;
    struct sos_state pre1, pre2, gain_s, eq1, eq2, pres, power[6];
    struct fos_state gain_fs;
    struct stage s1, s2;
    struct tone3 tone;
};

static const struct sos LOWPASS = { 0.00844253786f, 0.0168850757f, 0.00844253786f, 1.0f, -1.72374451f, 0.757514775f };

static struct knobs read_knobs(const float *k)
{
    return (struct knobs){
        .gain = GAIN_TAPER[point(k[K_GAIN])], .presence = POW2_TAPER[point(k[K_PRESENCE])],
        .volume = k[K_VOLUME] * 0.01f, .bass = POW2_TAPER[point(k[K_BASS])], .middle = k[K_MIDDLE] * 0.01f,
        .treble = k[K_TREBLE] * 0.01f,
    };
}

static void set_normal_gain(struct uk50 *s)
{
    s->gain_c = (struct fos){ (float)((double)(s->gain * 48000.0f) * 2.082347404199412e-05),
                              (float)((double)(s->gain * -48000.0f) * 2.082347404199412e-05), -0.9990535f };
}

static void set_bright_gain(struct uk50 *s)
{
    const double g = s->gain;
    s->bright_c = (struct sos){ (float)(g * 0.9952873806479687), (float)(g * -1.900935002398848),
                                (float)(g * 0.9056477065325083), 1.0f, -1.9005111f, 0.9013597f };
}

static float presence_k(float knob)
{
    return st_exp2f((float)((double)knob * 6.29) * 0.0830482021f);
}

/* UK 50: the shelf normalized by its a0 */
static void set_presence_normal(struct uk50 *s)
{
    const float e = presence_k(s->presence), p = e * 1.52062082f, q = 1.52062082f / e;
    const float inv = 1.0f / (q + 1.0f);
    s->pres_c = (struct sos){ st_fma(p, inv, inv), inv * 0.261052668f, st_fma(-p, inv, inv),
                              1.0f, inv * 0.261052668f, st_fma(-q, inv, inv) };
}

/* UK 50+: divided by a0 at each sample */
static void set_presence_bright(struct uk50 *s)
{
    const float e = presence_k(s->presence), p = e * 1.52062082f, q = 1.52062082f / e;
    s->pres_c = (struct sos){ p + 1.0f, 0.261052668f, 1.0f - p, q + 1.0f, 0.261052668f, 1.0f - q };
}

static inline void set_up(struct uk50 *s, const float *k, int bright)
{
    const struct knobs t = read_knobs(k);
    *s = (struct uk50){ 0 };
    s->gain = t.gain;
    s->presence = t.presence;
    s->volume = t.volume;
    s->bass = t.bass;
    s->middle = t.middle;
    s->treble = t.treble;
    if (bright) {
        set_bright_gain(s);
        tone_set_50p(&s->tone, s->bass, s->middle, s->treble);
        set_presence_bright(s);
    } else {
        set_normal_gain(s);
        tone_set_50(&s->tone, s->bass, s->middle, s->treble);
        set_presence_normal(s);
    }
}

static inline __attribute__((always_inline)) void play(struct uk50 *s, float *p, int frames, const float *knobs,
                                                       int enabled, int bright)
{
    const struct knobs t = read_knobs(knobs);
    float y[GP150_FRAMES], vol[GP150_FRAMES];
    const int n = frames <= GP150_FRAMES ? frames : GP150_FRAMES;
    if (!enabled || n <= 0) {
        for (int i = 0; bright && i < n; i++) {      /* the UK 50's glides wait while it is bypassed */
            s->gain = st_glide(s->gain, t.gain);
            s->volume = st_glide(s->volume, t.volume);
            s->middle = st_glide(s->middle, t.middle);
            s->treble = st_glide(s->treble, t.treble);
        }
        return;
    }
    if (s->presence != t.presence) {
        s->presence = t.presence;
        if (bright)
            set_presence_bright(s);
        else
            set_presence_normal(s);
    }
    for (int i = 0; i < n; i++)
        y[i] = p[2 * i];
    sos_block(bright ? &BRT_PRE1 : &NRM_PRE1, &s->pre1, y, n);
    sos_block(bright ? &BRT_PRE2 : &NRM_PRE2, &s->pre2, y, n);
    for (int i = 0; i < n; i++) {
        s->gain = st_glide(s->gain, t.gain);
        if (bright) {
            if (s->gain != t.gain)
                set_bright_gain(s);
            y[i] = sos_run(&s->bright_c, &s->gain_s, st_scale(y[i], 0.15));
        } else {
            if (s->gain != t.gain)
                set_normal_gain(s);
            y[i] = fos_run(&s->gain_c, &s->gain_fs, st_scale(y[i], 0.15));
        }
    }
    if (bright) {
        sos_block_div(&BRT_EQ1, &s->eq1, y, n);
        sos_block_div(&BRT_EQ2, &s->eq2, y, n);
    } else {
        sos_block(&LOWPASS, &s->eq1, y, n);
    }
    stage_exp_block(&s->s1, y, n, 50.0f, 0.3f);
    for (int i = 0; i < n; i++) {
        s->middle = st_glide(s->middle, t.middle);
        s->treble = st_glide(s->treble, t.treble);
        if (s->treble != t.treble || s->bass != t.bass || s->middle != t.middle) {
            s->bass = t.bass;
            if (bright)
                tone_set_50p(&s->tone, s->bass, s->middle, s->treble);
            else
                tone_set_50(&s->tone, s->bass, s->middle, s->treble);
        }
        y[i] = tone3_run(&s->tone, st_scale(y[i], 0.02));
    }
    stage_pow_block(&s->s2, y, n, 2.0f, 0.024414062f);
    for (int i = 0; i < n; i++) {
        s->volume = st_glide(s->volume, t.volume);
        vol[i] = s->volume;
        y[i] = bright ? sos_run_div_b1(&s->pres_c, &s->pres, y[i]) : sos_run(&s->pres_c, &s->pres, y[i]);
    }
    for (int j = 0; j < 6; j++)
        sos_block(&POWER[j], &s->power[j], y, n);
    for (int i = 0; i < n; i++)
        p[2 * i] = p[2 * i + 1] = y[i] * (bright ? 0.8f : 0.96f) * vol[i];
}

static void init_normal(void *s, const float *k) { set_up(s, k, 0); }
static void init_bright(void *s, const float *k) { set_up(s, k, 1); }
static void process_normal(void *s, float *io, int n, const float *k, int on) { play(s, io, n, k, on, 0); }
static void process_bright(void *s, float *io, int n, const float *k, int on) { play(s, io, n, k, on, 1); }

const struct gp150_fx gp150_uk50 = { 0x0700002du, "UK 50", sizeof(struct uk50), init_normal, process_normal };
const struct gp150_fx gp150_uk50p = { 0x0700002eu, "UK 50+", sizeof(struct uk50), init_bright, process_bright };
