/*
 * AMP UK 45, UK 45+ and UK 45JP of the GP-150 V1.1.1, as the QME-200's amps/brit45.c, brit45p.c and brit45jp.c: the
 * normal channel, the bright one, and both side by side. The tone stacks and the bright gain stages are generated from
 * the assembly (uk45_gen.h). Volume and Treble glide; the UK 45's wait while it is bypassed, the others' go on.
 */
#include "uk.h"
#include "uk50jp_data.h"              /* the tapers (the same tables) */
#include "uk45_gen.h"

enum { K_GAIN, K_PRESENCE, K_VOLUME, K_BASS, K_MIDDLE, K_TREBLE, K_GAIN2 };
enum { NORMAL, BRIGHT, JUMPED };

struct knobs { float gain, gain2, presence, volume, bass, middle, treble; };

struct uk45 {
    float volume, treble;                       /* glided */
    float gain, gain2, bass, middle, presence;  /* the last ones the filters were computed for */
    struct fos gain_c;
    struct sos pres_c;
    struct sos_state pre[3], lowpass, eq1, eq2, pres, power[4];
    struct fos_state gain_s;
    struct stage s1, s2;
    struct tone3 bright, tone;
};

static const struct sos PRE[3] = {
    { 8.66835117f, -12.232461f, 4.32761908f, 1.0f, -1.69532263f, 0.695464075f },
    { 6.3656559f, 8.13327122f, 2.26821351f, 1.0f, -0.966479659f, 0.185241282f },
    { 12.669198f, -13.541441f, 0.873773932f, 1.0f, 0.824133515f, -0.0143092619f },
};
static const struct sos POWER45[4] = {
    { 0.7141366f, -1.21010268f, 0.496114224f, 1.0f, -1.37630498f, 0.389905632f },
    { 1.13650489f, -1.22846186f, 0.124539718f, 1.0f, -1.08069324f, 0.0819266289f },
    { 1.21419013f, -0.0973869711f, 0.31159243f, 1.0f, 0.643924952f, 0.442201823f },
    { 1.13880515f, 0.488854766f, 0.059020821f, 1.0f, -0.361375928f, 0.0235728938f },
};
static const struct sos EQ1 = { 1.43362129f, -1.35572374f, 0.0659007356f, 1.0f, -0.867033482f, 0.0444645509f };
static const struct sos EQ2 = { 1.44427657f, -0.0109227272f, -0.00198525004f, 1.0f, 0.233996958f, 0.384088069f };
static const struct sos LOWPASS45 = { 0.00844253786f, 0.0168850757f, 0.00844253786f, 1.0f, -1.72374451f,
                                      0.757514775f };
static const struct sos LOWPASS45JP = { 0.00960737467f, 0.0192147493f, 0.00960737467f, 1.13797057f, -1.9615705f,
                                        0.862029493f };

static struct knobs read_knobs(const float *k)
{
    return (struct knobs){
        .gain = GAIN_TAPER[point(k[K_GAIN])], .gain2 = GAIN_TAPER[point(k[K_GAIN2])],
        .presence = POW2_TAPER[point(k[K_PRESENCE])], .volume = k[K_VOLUME] * 0.01f,
        .bass = GAIN_TAPER[point(k[K_BASS])], .middle = k[K_MIDDLE] * 0.01f, .treble = k[K_TREBLE] * 0.01f,
    };
}

static void set_gain(struct uk45 *s, int kind)
{
    if (kind == NORMAL) {
        s->gain_c = (struct fos){ s->gain * 0.999433398f, s->gain * -0.999433398f, -0.9988669f };
    } else if (kind == BRIGHT) {
        gain_set_45p(&s->bright, s->gain, 0.0f, 0.0f);
    } else {
        const double g = s->gain;
        s->gain_c = (struct fos){ (float)(g * 0.9994794381782413), (float)(g * -0.9994794381782413), -0.99895895f };
    }
}

static void set_presence(struct uk45 *s, int kind)
{
    const float arg = kind == NORMAL ? s->presence * 1.8851943f
                                     : (float)((double)s->presence * 22.7) * 0.0830482021f;
    const float e = st_exp2f(arg), p = e * 2.13883519f, q = 2.13883519f / e;
    s->pres_c = (struct sos){ p + 1.0f, 1.5339943f, 1.0f - p, q + 1.0f, 1.5339943f, 1.0f - q };
}

static inline void set_tone(struct uk45 *s, int kind)
{
    if (kind == NORMAL)
        tone_set_45(&s->tone, s->bass, s->middle, s->treble);
    else if (kind == BRIGHT)
        tone_set_45p(&s->tone, s->bass, s->middle, s->treble);
    else
        tone_set_45jp(&s->tone, s->bass, s->middle, s->treble);
}

static void set_up(struct uk45 *s, const float *k, int kind)
{
    const struct knobs t = read_knobs(k);
    *s = (struct uk45){ 0 };
    s->gain = kind == JUMPED ? t.gain * 0.5f : t.gain;
    s->gain2 = t.gain2;
    s->presence = t.presence;
    s->volume = t.volume;
    s->bass = t.bass;
    s->middle = t.middle;
    s->treble = t.treble;
    set_gain(s, kind);
    if (kind == JUMPED)
        gain_set_45jp(&s->bright, s->gain2, 0.0f, 0.0f);
    set_tone(s, kind);
    set_presence(s, kind);
}

static inline __attribute__((always_inline)) void play(struct uk45 *s, float *p, int frames, const float *knobs,
                                                       int enabled, int kind)
{
    const struct knobs t = read_knobs(knobs);
    const float gain = kind == JUMPED ? t.gain * 0.5f : t.gain;
    float x[GP150_FRAMES], y[GP150_FRAMES], vol[GP150_FRAMES];
    const int n = frames <= GP150_FRAMES ? frames : GP150_FRAMES;
    if (!enabled || n <= 0) {
        for (int i = 0; kind != NORMAL && i < n; i++) {
            s->volume = st_glide(s->volume, t.volume);
            s->treble = st_glide(s->treble, t.treble);
        }
        return;
    }
    if (s->gain != gain) {
        s->gain = gain;
        set_gain(s, kind);
    }
    if (kind == JUMPED && s->gain2 != t.gain2) {
        s->gain2 = t.gain2;
        gain_set_45jp(&s->bright, s->gain2, 0.0f, 0.0f);
    }
    if (s->presence != t.presence) {
        s->presence = t.presence;
        set_presence(s, kind);
    }
    for (int i = 0; i < n; i++)
        x[i] = p[2 * i];
    for (int j = 0; j < 3; j++)
        sos_block(&PRE[j], &s->pre[j], x, n);
    if (kind == NORMAL) {
        for (int i = 0; i < n; i++)
            y[i] = sos_run(&LOWPASS45, &s->lowpass, fos_run(&s->gain_c, &s->gain_s, x[i])) * 0.13f;
    } else {
        for (int i = 0; i < n; i++)
            y[i] = tone3_run_std(&s->bright, x[i]);
        sos_block(&EQ1, &s->eq1, y, n);
        sos_block(&EQ2, &s->eq2, y, n);
        if (kind == BRIGHT) {
            for (int i = 0; i < n; i++)
                y[i] = st_scale(y[i], 0.13);
        } else {
            for (int i = 0; i < n; i++) {
                const float nr = sos_run_div(&LOWPASS45JP, &s->lowpass, fos_run(&s->gain_c, &s->gain_s, x[i]));
                y[i] = st_scale(nr + y[i], 0.13);
            }
        }
    }
    stage_exp_block(&s->s1, y, n, 40.0f, 0.2f);
    for (int i = 0; i < n; i++) {
        s->volume = st_glide(s->volume, t.volume);
        s->treble = st_glide(s->treble, t.treble);
        if (s->treble != t.treble || s->bass != t.bass || s->middle != t.middle) {
            s->bass = t.bass;
            s->middle = t.middle;
            set_tone(s, kind);
        }
        y[i] = kind == NORMAL ? tone3_run_b1b0(&s->tone, y[i] * 0.1f) : tone3_run(&s->tone, st_scale(y[i], 0.1));
        vol[i] = s->volume;
    }
    stage_pow_block(&s->s2, y, n, 1.5f, 0.0068359375f);
    for (int i = 0; i < n; i++)
        y[i] = sos_run_div_b1(&s->pres_c, &s->pres, y[i]);
    for (int j = 0; j < 4; j++)
        sos_block(&POWER45[j], &s->power[j], y, n);
    for (int i = 0; i < n; i++)
        p[2 * i] = p[2 * i + 1] = kind == NORMAL ? vol[i] * 1.39793491f * y[i] : y[i] * 0.4f * vol[i];
}

static void init_uk45(void *s, const float *k) { set_up(s, k, NORMAL); }
static void process_uk45(void *s, float *io, int n, const float *k, int on) { play(s, io, n, k, on, NORMAL); }
static void init_uk45p(void *s, const float *k) { set_up(s, k, BRIGHT); }
static void process_uk45p(void *s, float *io, int n, const float *k, int on) { play(s, io, n, k, on, BRIGHT); }
static void init_uk45jp(void *s, const float *k) { set_up(s, k, JUMPED); }
static void process_uk45jp(void *s, float *io, int n, const float *k, int on) { play(s, io, n, k, on, JUMPED); }

const struct gp150_fx gp150_uk45 = { 0x0700002au, "UK 45", sizeof(struct uk45), init_uk45, process_uk45 };
const struct gp150_fx gp150_uk45p = { 0x0700002bu, "UK 45+", sizeof(struct uk45), init_uk45p, process_uk45p };
const struct gp150_fx gp150_uk45jp = { 0x0700002cu, "UK 45JP", sizeof(struct uk45), init_uk45jp, process_uk45jp };
