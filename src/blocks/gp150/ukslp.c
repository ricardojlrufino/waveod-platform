/*
 * AMP UK SLP of the GP-150 V1.1.1, as the QME-200's amps/britslp.c: the knobs of the tone stack and Presence glide
 * once a block, bypassed too; the coefficients of the filters are normalized when computed. The envelope the module
 * follows before its clipper is read by nothing and is left out.
 */
#include "uk.h"
#include "uk50jp_data.h"
#include "ukslp_data.h"
#include "ukx_gen.h"

enum { K_GAIN, K_PRESENCE, K_VOLUME, K_BASS, K_MIDDLE, K_TREBLE };

struct ukslp {
    float gain, volume;                         /* glided per sample */
    float bass, middle, treble, presence;       /* glided per block */
    struct fos gain_c;
    struct sos pres_c;
    struct sos_state pre1[3], pre2[3], pres, power[4];
    struct fos_state gain_s, lowpass;
    struct stage s1;
    struct tone3 tone;
};

static const struct sos PRE1[3] = {
    { 1.07985413f, -2.01211238f, 0.932286322f, 1.0f, -1.8630662f, 0.863096416f },
    { 1.99079502f, 1.06380653f, 0.0368783027f, 1.0f, 0.424814105f, -0.0193562936f },
    { 2.0000875f, 1.72515762f, -0.0755696297f, 1.0f, 0.863505721f, -0.0352805033f },
};
static const struct sos PRE2[3] = {
    { 1.102543f, -2.01794338f, 0.92193079f, 1.0f, -1.80431855f, 0.81333375f },
    { 1.68658614f, -2.08662438f, 0.602421761f, 1.0f, -1.23711324f, 0.357012331f },
    { 2.00000668f, -0.173025891f, 0.00425857166f, 1.0f, -0.086438179f, 0.00224136072f },
};
static const struct sos POWER_SLP[4] = {
    { 0.440439016f, -0.744888961f, 0.30445001f, 1.0f, -1.6883359f, 0.689268947f },
    { 0.692510366f, 0.693451226f, 0.259004533f, 1.0f, 1.27594471f, 0.620744765f },
    { 0.492619276f, -0.0815684199f, 0.00903899223f, 1.0f, -0.0412581973f, 0.0173591431f },
    { 0.837319076f, 0.224882454f, 0.0128339473f, 1.0f, 0.61361897f, 0.232581615f },
};
static const struct fos LOWPASS = { 0.049797982f, 0.049797982f, -0.900404036f };

static void set_gain(struct ukslp *s)
{
    s->gain_c = (struct fos){ s->gain * 0.999526739f, s->gain * -0.999526739f, -0.99905354f };
}

/* the high shelf from A = 2^arg, divided by its a0 */
static void set_presence(struct ukslp *s, float arg)
{
    const float A = st_exp2f(arg);
    const float am1 = A + -1.0f, ap1 = A + 1.0f, sq = st_sqrt(A) * 1.16852152f;
    const float t2 = ap1 - am1 * 0.459696114f, t1 = am1 * 0.459696114f + ap1;
    const float inv = 1.0f / (t2 + sq), g = inv * A;
    s->pres_c = (struct sos){ g * (t1 + sq), (ap1 * 0.459696114f + am1) * -2.0f * g, g * (t1 - sq), 1.0f,
                              (am1 - ap1 * 0.459696114f) * (inv + inv), inv * (t2 - sq) };
}

static void init(void *state, const float *k)
{
    struct ukslp *s = state;
    *s = (struct ukslp){ 0 };
    s->presence = k[K_PRESENCE] * 0.005f;
    s->gain = SLP_INIT_TAPER[point(k[K_GAIN])];
    s->volume = k[K_VOLUME] * 0.01f;
    s->bass = k[K_BASS] * 0.01f;
    s->middle = k[K_MIDDLE] * 0.01f;
    s->treble = k[K_TREBLE] * 0.01f;
    set_gain(s);
    tone_set_slp(&s->tone, s->bass, s->middle, s->treble);
    set_presence(s, k[K_PRESENCE] * 0.0034589576f);
}

static void process(void *state, float *p, int frames, const float *k, int enabled)
{
    struct ukslp *s = state;
    const float presence = k[K_PRESENCE] * 0.005f, volume = k[K_VOLUME] * 0.01f, bass = k[K_BASS] * 0.01f;
    const float gain = POW2_TAPER[point(k[K_GAIN])], middle = k[K_MIDDLE] * 0.01f, treble = k[K_TREBLE] * 0.01f;
    if (s->bass != bass || s->middle != middle || s->treble != treble) {
        s->bass = st_glide_by(s->bass, bass, 0.004f);
        s->middle = st_glide_by(s->middle, middle, 0.004f);
        s->treble = st_glide_by(s->treble, treble, 0.004f);
        tone_set_slp(&s->tone, s->bass, s->middle, s->treble);
    }
    if (s->presence != presence) {
        s->presence = st_glide_by(s->presence, presence, 0.004f);
        set_presence(s, s->presence * 0.691791534f);
    }
    if (!enabled)
        return;

    float x[GP150_FRAMES], vol[GP150_FRAMES];
    const int n = frames <= GP150_FRAMES ? frames : GP150_FRAMES;
    for (int i = 0; i < n; i++)
        x[i] = p[2 * i];
    for (int j = 0; j < 3; j++)
        sos_block(&PRE1[j], &s->pre1[j], x, n);
    for (int i = 0; i < n; i++) {
        s->gain = st_glide(s->gain, gain);
        s->volume = st_glide(s->volume, volume);
        vol[i] = s->volume;
        if (s->gain != gain)
            set_gain(s);
        x[i] = fos_run(&s->gain_c, &s->gain_s, x[i]);
    }
    for (int j = 0; j < 3; j++)
        sos_block(&PRE2[j], &s->pre2[j], x, n);
    for (int i = 0; i < n; i++)
        x[i] = fos_run(&LOWPASS, &s->lowpass, tone3_run_std(&s->tone, x[i]));
    {
        float buf[STAGE_BLOCK_PTS];
        STAGE_BLOCK_POINTS(&s->s1, x, n, buf, clip_env1(v, 10.0f, 0.2f));
        stage_block_fir(&s->s1, buf, x, n);
    }
    for (int i = 0; i < n; i++)
        x[i] = sos_run(&s->pres_c, &s->pres, x[i]);
    for (int j = 0; j < 4; j++)
        sos_block(&POWER_SLP[j], &s->power[j], x, n);
    for (int i = 0; i < n; i++)
        p[2 * i] = p[2 * i + 1] = vol[i] * 120.0f * x[i];
}

const struct gp150_fx gp150_ukslp = { 0x07000030u, "UK SLP", sizeof(struct ukslp), init, process };
