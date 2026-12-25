/* See nam.h. */
#include "board/gp150/nam.h"
#include "dsp/biquad.h"
#include "dsp/fmath.h"
#include "fw/crc32.h"
#include "nam/a2.h"
#include "nam/capture.h"

#define ADC_TO_NAM 0.45659f             /* the chain's full scale is +-2.19, NAM's +-1 */
#define FRAMES_MAX 64

struct gp_nam {
    struct a2 net;
    float norm, g_in, g_out, knob[3];
    struct biquad_coef eq[3];
    struct biquad_state z[3][2];
    float buf[FRAMES_MAX];
};

static float gain_of(float knob) { return fm_pow10((knob - 50.0f) * 0.4f * 0.05f); }

static void tone(struct gp_nam *s, const float *knobs, int force)
{
    for (int i = 0; i < 3; i++) {
        if (!force && knobs[2 + i] == s->knob[i])
            continue;
        s->knob[i] = knobs[2 + i];
        float db = (s->knob[i] - 50.0f) * 0.24f;
        if (i == 0)
            biquad_low_shelf(&s->eq[i], 100.0f, 0.70710678f, db);
        else if (i == 1)
            biquad_peak(&s->eq[i], 700.0f, 0.7f, db);
        else
            biquad_high_shelf(&s->eq[i], 3000.0f, 0.70710678f, db);
    }
}

int gp_nam_load(uint32_t state, uint32_t state_size, uint32_t fast, uint32_t fast_size, const uint8_t *capture,
                const float *knobs)
{
    const struct nam_capture *h = (const struct nam_capture *)capture;
    const uint8_t *w = capture + NAM_CAPTURE_HEADER;
    if (state_size < sizeof(struct gp_nam) || fast_size < (A2_DW_FLOATS + A2_LIN_FLOATS) * 4u ||
        !nam_capture_is(capture, NAM_CAPTURE_BYTES) || crc32(0, w, A2_NUM_WEIGHTS * 4) != h->crc)
        return -1;
    struct gp_nam *s = (struct gp_nam *)(uintptr_t)state;
    for (uint32_t *p = (uint32_t *)s, *end = p + sizeof *s / 4; p < end; p++)
        *p = 0;
    float *dw = (float *)(uintptr_t)fast;
    a2_init(&s->net, dw, dw + A2_DW_FLOATS, (const float *)w);  /* copied: the slot may be written while it plays */
    float loud = h->loudness;
    if (!(loud > -60.0f && loud < 20.0f))
        loud = -18.0f;
    s->norm = fm_pow10((-18.0f - loud) * 0.05f);
    tone(s, knobs, 1);
    s->g_in = gain_of(knobs[0]) * ADC_TO_NAM;
    s->g_out = knobs[1] < 0.5f ? 0.0f : gain_of(knobs[1]) * s->norm;
    return 0;
}

void gp_nam_process(uint32_t state, float *io, int frames, const float *knobs)
{
    struct gp_nam *s = (struct gp_nam *)(uintptr_t)state;
    if (frames > FRAMES_MAX)
        return;
    tone(s, knobs, 0);
    float in = gain_of(knobs[0]) * ADC_TO_NAM, out = knobs[1] < 0.5f ? 0.0f : gain_of(knobs[1]) * s->norm;
    float gi = s->g_in, di = (in - gi) / (float)frames, go = s->g_out, dg = (out - go) / (float)frames;
    for (int i = 0; i < frames; i++) {
        gi += di;
        s->buf[i] = 0.5f * (io[2 * i] + io[2 * i + 1]) * gi;
    }
    a2_process(&s->net, s->buf, s->buf, frames);
    for (int i = 0; i < frames; i++) {
        go += dg;
        io[2 * i] = io[2 * i + 1] = s->buf[i] * go / ADC_TO_NAM;
    }
    for (int k = 0; k < 3; k++)
        if (s->knob[k] != 50.0f)
            biquad_stereo(s->z[k], &s->eq[k], io, frames);
    s->g_in = in;
    s->g_out = out;
}
