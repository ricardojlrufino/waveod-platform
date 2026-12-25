/*
 * The converters: ALSA capture and playback, 64 frames a period, in a SCHED_FIFO thread, in S32_LE or, if the card
 * has no such thing, S16_LE. One card, its two streams linked; or (outcard) the playback on a second card with a
 * clock of its own: the capture sets the pace and the output is resampled to follow. Or (avcard) the card as above and
 * the same sound also on a second playback, the box's AV output, which may fail or be missing without the card
 * noticing. The ALSA set-up, the resampler
 * and the restarts after an xrun are those of linux-gp150/scripts/kvm32/gpchain.c, proven on the box.
 *
 * The card may be missing at the start or leave (a USB one unplugged): the thread then runs the effects on the
 * clock, in silence, and tries to open it again every second, so the program, and the panel on it, stay up.
 *
 * On the pedal the block runs in an interrupt, so the main loop never changes an effect half way through one. Here
 * the loader waits for the block in progress (audio_sync) after taking an effect out; the thread also shares its CPU
 * with the main one, which has no real-time priority.
 */
#define _GNU_SOURCE
#include <alsa/asoundlib.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "board/gp150/board.h"
#include <sys/resource.h>
#include "linux.h"
#include "platform/linux/kmsg.h"
#include "platform/time.h"

#define RATE    48000
#define FRAMES  FX_FRAMES
#define RAMP    0.01f               /* per sample, as the pedal: about 2 ms */
#define CLIP    1.0f
#define MAX_CH  32

static struct audio_options opt;
static snd_pcm_t *pb, *cp;
static unsigned cap_ch, play_ch;
static long q_min = 1L << 30, q_max;     /* the output card's queue since the last report, frames */
static double q_ppm;                /* and the correction of its clock */
static int out_l, out_r;            /* the output channels in use: a card with one output plays both on it */
struct resampler { float h[4][2]; double t; };
static struct resampler main_rs;
/* the AV output, beside the card's own playback: a clock, a queue and a resampler of its own */
static struct { snd_pcm_t *h; unsigned ch; int s16; double queued, sum, ratio; long qmin, qmax; double ppm;
                uint32_t xruns; struct resampler rs; } av;
static volatile float in_gain = 1.0f, out_gain = 0.3f;     /* the options, changed from the panel */
static volatile int card_up;
static int told;
static unsigned devrate = RATE;   /* the main card's own rate: RATE, or 44100 for a card that only does that (converted here) */
static int cap_16, play_16;         /* the card takes S16_LE, not S32_LE */
static snd_pcm_uframes_t buffer;
static pthread_t thread;
static volatile int running, muted, mono_r;
static volatile float volume = 1.0f, peak_in, peak_out, raw_in, raw_out;      /* raw: audio_headroom */
static volatile uint32_t blocks, xruns, worst_us, recent_us;
static float level[MAX_CH + 1];      /* peaks since the last report: each input of the card, then what is sent */
static uint32_t turn;               /* odd while the effects run */
/* the last late block (over LATE_US), for the main thread to print */
#ifdef WAVEOD_A64             /* a NAM Full alone takes over 900 us: only blocks over their time are told */
#define LATE_US 1333
#else
#define LATE_US 1000
#endif
static volatile struct { uint32_t n, at, took, cpu, faults, switches; } late;

/* a card change asked by the main thread (audio_switch, on SIGHUP): the card loop stops between two blocks, the thread
   closes the card and opens the new one, the program and the panel stay up */
static pthread_mutex_t switch_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int switch_asked;
static struct { char card[64]; int in, out_l, out_r; } want;
static char card_name[64];          /* opt.card while a card taken by audio_switch is in use */

void audio_mute(int on) { muted = on; }
void audio_gains(float *in, float *out)
{
    *in = in_gain;
    *out = out_gain;
}
void audio_set_gains(float in, float out)
{
    in_gain = in;
    out_gain = out;
}
void audio_cards(const char **in, const char **out)
{
    *in = opt.card;
    *out = opt.outcard;
}
int audio_card_up(void) { return card_up; }
/* waveboxctl plug is changing the card: it makes /run/wavebox-connecting for the time (about 10 s) and removes it at the end */
int audio_plugging(void)
{
    struct stat st;
    return !stat("/run/wavebox-connecting", &st) && time(0) - st.st_mtime < 40;
}

/* the card's own rate while it is up: RATE, or another (44100) that is converted here; 0 = no card */
unsigned audio_rate(void) { return card_up ? devrate : 0; }

void audio_sync(void)
{
    __sync_synchronize();
    uint32_t at = __atomic_load_n(&turn, __ATOMIC_SEQ_CST);
    while ((at & 1) && __atomic_load_n(&turn, __ATOMIC_SEQ_CST) == at)
        usleep(100);
}
void audio_set_mono(int on) { mono_r = on; }
uint32_t audio_blocks(void) { return blocks; }
uint32_t audio_xruns(void) { return xruns; }
uint32_t audio_cpu(void)
{
    uint32_t us = recent_us;
    recent_us = 0;
    return us * 100u / (1000000u * FRAMES / RATE);
}
void audio_set_volume(uint32_t v) { volume = (float)v / 255.0f; }

void audio_headroom(float *in, float *out)
{
    *in = raw_in;
    *out = raw_out;
    raw_in = raw_out = 0.0f;
}

void audio_peaks(float *in, float *out)
{
    *in = peak_in;
    *out = peak_out;
    peak_in = peak_out = 0.0f;
}

static uint64_t micros(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

static uint64_t cpu_micros(void)
{
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

/* one block: x, mono, to out, stereo, both -1..1 */
static void block(const float *x, float *out)
{
    static float fade;
    float io[2 * FRAMES], aux[2 * FRAMES];
    for (int f = 0; f < FRAMES; f++) {
        float v = x[f] * in_gain;
        if (fabsf(x[f]) > raw_in)
            raw_in = fabsf(x[f]);
        io[2 * f] = io[2 * f + 1] = aux[2 * f] = aux[2 * f + 1] = v;
        if (fabsf(v) > peak_in)
            peak_in = fabsf(v);
    }
    struct rusage before, after;
    getrusage(RUSAGE_THREAD, &before);
    uint64_t t = micros(), c = cpu_micros();
    __atomic_add_fetch(&turn, 1, __ATOMIC_SEQ_CST);
    fx_process(io, aux);
    __atomic_add_fetch(&turn, 1, __ATOMIC_SEQ_CST);
    uint32_t took = (uint32_t)(micros() - t);
    if (took > worst_us)
        worst_us = took;
    if (took > recent_us)
        recent_us = took;
    if (took > LATE_US) {
        getrusage(RUSAGE_THREAD, &after);
        late.at = time_ms();
        late.took = took;
        late.cpu = (uint32_t)(cpu_micros() - c);
        late.faults = (uint32_t)(after.ru_minflt - before.ru_minflt + after.ru_majflt - before.ru_majflt);
        late.switches = (uint32_t)(after.ru_nivcsw - before.ru_nivcsw + after.ru_nvcsw - before.ru_nvcsw);
        late.n++;
    }
    float gain = out_gain * volume;
    for (int f = 0; f < FRAMES; f++) {
        fade += ((muted ? 0.0f : 1.0f) - fade) * RAMP;
        for (int c = 0; c < 2; c++) {
            float v = io[2 * f + c] * gain * fade;
            if (fabsf(v) > raw_out)
                raw_out = fabsf(v);
            v = v != v ? 0.0f : v > CLIP ? CLIP : v < -CLIP ? -CLIP : v;
            out[2 * f + c] = v;
            if (fabsf(v) > peak_out)
                peak_out = fabsf(v);
        }
        if (mono_r)
            out[2 * f + 1] = out[2 * f];
    }
    blocks++;
}

static void silence(snd_pcm_t *h, snd_pcm_uframes_t frames)
{
    static int32_t zero[FRAMES * MAX_CH];
    for (snd_pcm_uframes_t done = 0; done < frames; done += FRAMES)
        snd_pcm_writei(h, zero, frames - done < FRAMES ? frames - done : FRAMES);
}

/* one card: the capture first, alone, until it gives sound: a USB card just plugged in may take longer to its first
 * block than the playback's queue lasts, which stopped both (they are linked) and started them again, over and over. Then
 * the playback with its whole buffer queued, right after a block was read (the same queue as if both had started
 * together), and the link, so that one that stops still stops the other. warm_ms: how long the capture took, -1 = it gave
 * nothing, and the next read fails. */
#define WARM_BLOCKS 8
#define WARM_MS     500                      /* at most, for each block */
static int warm_ms;

static void start_one_card(void)
{
    static int32_t drop[FRAMES * MAX_CH];
    uint64_t t = micros();
    snd_pcm_start(cp);
    for (int n = 0; n < WARM_BLOCKS || snd_pcm_avail_update(cp) >= FRAMES; n++)
        if (snd_pcm_wait(cp, WARM_MS) <= 0 || snd_pcm_readi(cp, drop, FRAMES) != FRAMES) {
            warm_ms = -1;
            snd_pcm_drop(cp);
            return;
        }
    warm_ms = (int)((micros() - t) / 1000u);
    silence(pb, buffer);
    snd_pcm_start(pb);
    snd_pcm_link(pb, cp);
}

/* Two cards: the queue at its target, each one started */
static void restart(void)
{
    if (!opt.outcard)
        snd_pcm_unlink(pb);
    snd_pcm_drop(pb);
    snd_pcm_drop(cp);
    snd_pcm_prepare(pb);
    snd_pcm_prepare(cp);
    if (!opt.outcard) {
        start_one_card();
        return;
    }
    silence(pb, (snd_pcm_uframes_t)opt.outfill);
    snd_pcm_start(pb);
    snd_pcm_start(cp);
}

/* two cards, the output alone failed: the capture goes on (restarting a USB one over and over can hang it) */
static void restart_playback(void)
{
    snd_pcm_drop(pb);
    snd_pcm_prepare(pb);
    silence(pb, (snd_pcm_uframes_t)opt.outfill);
    snd_pcm_start(pb);
}

/* cubic (Catmull-Rom) interpolation, stereo; step = input frames per output frame, about 1 */
static int resample(struct resampler *rs, const float *in, double step, float *out)
{
    float (*h)[2] = rs->h;
    double t = rs->t;
    int m = 0;
    for (int i = 0; i < FRAMES; i++) {
        memmove(h[0], h[1], 3 * sizeof h[0]);
        h[3][0] = in[2 * i];
        h[3][1] = in[2 * i + 1];
        for (; t < 1.0; t += step, m++)
            for (int c = 0; c < 2; c++) {
                float p0 = h[0][c], p1 = h[1][c], p2 = h[2][c], p3 = h[3][c], u = (float)t;
                out[2 * m + c] = p1 + 0.5f * u * (p2 - p0 + u * (2 * p0 - 5 * p1 + 4 * p2 - p3 +
                                                                u * (3 * (p1 - p2) + p3 - p0)));
            }
        t -= 1.0;
    }
    rs->t = t;
    return m;
}

/* PI on the queue's error, at most 0.5%: the ratio of input frames per output frame that keeps the queue at outfill */
static void queue_pi(snd_pcm_t *h, double *queued, double *sum, double *ratio, long *lo, long *hi, double *ppm)
{
    snd_pcm_sframes_t q;
    if (snd_pcm_delay(h, &q))
        return;
    if (q < *lo)
        *lo = q;
    if (q > *hi)
        *hi = q;
    *queued += ((double)q - *queued) * (FRAMES / (RATE * 0.2));
    double err = *queued - opt.outfill;
    *sum += 5.2e-6 * err * FRAMES / RATE;
    *sum = *sum > 4e-3 ? 4e-3 : *sum < -4e-3 ? -4e-3 : *sum;
    double d = 2.1e-5 * err + *sum;
    *ratio = 1.0 - (d > 5e-3 ? 5e-3 : d < -5e-3 ? -5e-3 : d);
    *ppm = 1e6 * (*ratio - 1.0);
}

/* the AV output's own gain: its DAC is at the maximum already and it is a line output, so quiet. Above 0.8 the peaks are
 * rounded off towards 1 instead of cut */
static float av_boost(float s)
{
    if (opt.av_gain == 1.0f)
        return s;
    s *= opt.av_gain;
    float a = fabsf(s);
    return a <= 0.8f ? s : copysignf(0.8f + 0.2f * tanhf((a - 0.8f) / 0.2f), s);
}

static void av_close(void)
{
    if (av.h)
        snd_pcm_close(av.h);
    av.h = 0;
}

static void av_restart(void)
{
    snd_pcm_drop(av.h);
    snd_pcm_prepare(av.h);
    silence(av.h, (snd_pcm_uframes_t)opt.outfill);
    snd_pcm_start(av.h);
    av.queued = opt.outfill;
    av.sum = 0.0;
    av.ratio = 1.0;
}

/* the block to the AV output; it does not take the card down with it */
static void av_write(const float *y)
{
    static int32_t buf[(FRAMES + 8) * MAX_CH];
    int16_t *b16 = (int16_t *)buf;
    float res[2 * (FRAMES + 8)];
    int n = resample(&av.rs, y, 1.0 / av.ratio, res);
    for (int f = 0; f < n; f++)
        for (int c = 0; c < 2; c++) {
            float s = av_boost(res[2 * f + c]);
            s = s > CLIP ? CLIP : s < -CLIP ? -CLIP : s;
            unsigned k = (unsigned)f * av.ch + (unsigned)c;
            if (av.s16)
                b16[k] = (int16_t)(s * 32767.0f);
            else
                buf[k] = (int32_t)(s * 2147483392.0f);
        }
    snd_pcm_sframes_t w = snd_pcm_writei(av.h, buf, (snd_pcm_uframes_t)n);
    if (w != n) {
        av.xruns++;
        if (w == -ENODEV || w == -ESHUTDOWN || av.xruns > 100000) {
            fprintf(stderr, "audio: the AV output is gone\n");
            av_close();
        } else {
            av_restart();
        }
        return;
    }
    queue_pi(av.h, &av.queued, &av.sum, &av.ratio, &av.qmin, &av.qmax, &av.ppm);
}

/* the card at its own rate (devrate != RATE): its input is kept here, and the engine's output, both interpolated */
#define RING 4096                            /* a power of two: the frames the resampling keeps */
#define SRC_W 96                             /* windowed sinc: 2*SRC_W taps, Blackman-Harris */
#define SRC_MAXP 480                         /* the phases: fout / gcd(fin, fout), 160 and 147 for 48 and 44.1 kHz */
static float cap_ring[RING];                 /* the chosen input, at the card's rate */
static float eng_ring[2][RING];              /* the engine's output, at RATE, stereo */
static float cap_tab[SRC_MAXP * 2 * SRC_W], eng_tab[SRC_MAXP * 2 * SRC_W];
static unsigned src_g = 1;                   /* gcd of the two rates: a fraction num/fout is phase num / src_g, exactly */

static unsigned gcd_u(unsigned a, unsigned b)
{
    while (b) {
        unsigned t = a % b;
        a = b;
        b = t;
    }
    return a;
}

/* the filter for fin -> fout: the cutoff is 95% of the lower Nyquist; each phase's taps sum to 1 (no gain change) */
static void src_table(float *tab, unsigned fin, unsigned fout)
{
    double fc = 0.95 * (fin < fout ? fin : fout) / 2.0 / fin;      /* cycles per input frame */
    unsigned phases = fout / src_g;
    for (unsigned p = 0; p < phases; p++) {
        double u = (double)p / phases, sum = 0.0;
        float *row = tab + p * 2 * SRC_W;
        for (int j = 0; j < 2 * SRC_W; j++) {
            double d = u + (SRC_W - 1 - j), x = 2.0 * fc * d, wx = d / SRC_W;
            double sinc = fabs(x) < 1e-9 ? 1.0 : sin(M_PI * x) / (M_PI * x);
            double win = 0.35875 + 0.48829 * cos(M_PI * wx) + 0.14128 * cos(2 * M_PI * wx) + 0.01168 * cos(3 * M_PI * wx);
            double h = 2.0 * fc * sinc * (fabs(wx) < 1.0 ? win : 0.0);
            row[j] = (float)h;
            sum += h;
        }
        for (int j = 0; j < 2 * SRC_W; j++)
            row[j] = (float)(row[j] / sum);
    }
}

/* the value between the frames ip and ip+1, at phase p of the table (num / src_g of the way): taps ip-SRC_W+1 .. ip+SRC_W */
static float src_pick(const float *ring, long long ip, unsigned p, const float *tab)
{
    const float *row = tab + (size_t)p * 2 * SRC_W;
    long long k0 = ip - SRC_W + 1;
    float s = 0.0f;
    for (int j = 0; j < 2 * SRC_W; j++)
        s += ring[(k0 + j) & (RING - 1)] * row[j];
    return s;
}

/* a read or a write failed. 1 = the card is given up: it is not there, or it failed FAILS times without STEADY blocks in
 * between. A USB card just plugged in may fail for a while, and restarting it over and over keeps it so: after a few
 * times audio_thread closes it and waits before the next try */
#define FAILS  8
#define STEADY 750                           /* blocks, 1 s */
static struct { const char *what; long got; int n; uint32_t at; } lost;     /* the last failure, how many in a row, its block */

static int card_failed(const char *what, long got)
{
    xruns++;
    if (blocks - lost.at > STEADY)
        lost.n = 0;
    lost.what = what;
    lost.got = got;
    lost.at = blocks;
    lost.n++;
    return got == -ENODEV || got == -ESHUTDOWN || lost.n > FAILS;
}

static void *card_loop(void *unused)
{
    static int32_t in[FRAMES * MAX_CH], out[(FRAMES + 8) * MAX_CH], dev[256 * MAX_CH];
    int16_t *in16 = (int16_t *)in, *out16 = (int16_t *)out, *dev16 = (int16_t *)dev;
    float x[FRAMES], y[2 * FRAMES], res[2 * (FRAMES + 8)];
    double queued = opt.outfill, sum = 0.0, ratio = 1.0;    /* two cards: the output's queue, and its correction */
    long long cap_in = 0, kout = 0, eng = 0, jw = 0;        /* converted: frames read, RATE frames made, frames written */
    (void)unused;
    if (devrate != RATE && opt.outcard) {      /* the frames the filter looks ahead for are silence: waiting for them would */
        memset(cap_ring, 0, sizeof cap_ring);  /* empty the output's queue before its first block */
        cap_in = SRC_W + 1;
    }
    lost.n = 0;
    lost.at = blocks;
    restart();
    if (av.h)
        av_restart();
    while (running && !switch_asked) {
        int fatal = 0;
        if (devrate == RATE) {
            snd_pcm_sframes_t r = snd_pcm_readi(cp, in, FRAMES);
            if (r != FRAMES) {
                if (card_failed("read", r))
                    break;
                restart();
                queued = opt.outfill;
                continue;
            }
            for (int f = 0; f < FRAMES; f++)
                for (unsigned c = 0; c < cap_ch; c++) {
                    unsigned k = (unsigned)f * cap_ch + c;
                    float s = cap_16 ? (float)in16[k] * (1.0f / 32768.0f) : (float)in[k] * (1.0f / 2147483648.0f);
                    if (fabsf(s) > level[c])
                        level[c] = fabsf(s);
                    if ((int)c == opt.in)
                        x[f] = s;
                }
        } else {
            /* read on until the RATE frames of this block are interpolated from the card's own frames */
            long long need = ((kout + FRAMES - 1) * (long long)devrate) / RATE + SRC_W + 1;
            snd_pcm_sframes_t r = 0;
            while (cap_in < need) {
                long long want = need - cap_in < 64 ? need - cap_in : 64;
                r = snd_pcm_readi(cp, in, (snd_pcm_uframes_t)want);
                if (r != want)
                    break;
                for (long long f = 0; f < want; f++)
                    for (unsigned c = 0; c < cap_ch; c++) {
                        unsigned k = (unsigned)f * cap_ch + c;
                        float s = cap_16 ? (float)in16[k] * (1.0f / 32768.0f) : (float)in[k] * (1.0f / 2147483648.0f);
                        if (fabsf(s) > level[c])
                            level[c] = fabsf(s);
                        if ((int)c == opt.in)
                            cap_ring[(cap_in + f) & (RING - 1)] = s;
                    }
                cap_in += want;
            }
            if (cap_in < need) {
                static int told_read = 3;            /* the first few: what the card said */
                if (told_read-- > 0)
                    fprintf(stderr, "audio: read %ld of %lld at %u Hz: %s\n", (long)r, need - cap_in, devrate,
                            r < 0 ? snd_strerror((int)r) : "short");
                if (card_failed("read", r))
                    break;
                restart();
                queued = opt.outfill;
                continue;
            }
            for (int f = 0; f < FRAMES; f++) {
                long long pos = (kout + f) * (long long)devrate;
                x[f] = src_pick(cap_ring, pos / RATE, (unsigned)((pos % RATE) / src_g), cap_tab);
            }
            kout += FRAMES;
        }
        block(x, y);
        for (int f = 0; f < 2 * FRAMES; f++)
            if (fabsf(y[f]) > level[MAX_CH])
                level[MAX_CH] = fabsf(y[f]);
        if (devrate == RATE || opt.outcard) {  /* two cards: only the input is at devrate, the output is at RATE */
            int n = FRAMES;
            if (opt.outcard)
                n = resample(&main_rs, y, 1.0 / ratio, res);
            const float *from = opt.outcard ? res : y;
            for (int f = 0; f < n; f++)
                for (int c = 0; c < 2; c++) {
                    float s = from[2 * f + c];
                    if (opt.outcard)
                        s = av_boost(s);
                    s = s > CLIP ? CLIP : s < -CLIP ? -CLIP : s;    /* the interpolation can overshoot */
                    unsigned k = (unsigned)f * play_ch + (unsigned)(c ? out_r : out_l);
                    if (play_16)
                        out16[k] = (int16_t)(s * 32767.0f);
                    else
                        out[k] = (int32_t)(s * 2147483392.0f);
                }
            snd_pcm_sframes_t w = snd_pcm_writei(pb, out, (snd_pcm_uframes_t)n);
            if (w != n) {
                if (card_failed("write", w))
                    break;
                if (opt.outcard)
                    restart_playback();
                else
                    restart();
                queued = opt.outfill;
                continue;
            }
            if (opt.outcard)
                queue_pi(pb, &queued, &sum, &ratio, &q_min, &q_max, &q_ppm);
        } else {
            for (int f = 0; f < FRAMES; f++)
                for (int c = 0; c < 2; c++) {
                    float s = y[2 * f + c];
                    eng_ring[c][(eng + f) & (RING - 1)] = s > CLIP ? CLIP : s < -CLIP ? -CLIP : s;
                }
            eng += FRAMES;
            /* the card's frames whose RATE neighbours (up to two behind, two ahead) are all made */
            for (;;) {
                int n = 0;
                while (n < 256 && ((jw + n) * (long long)RATE) / (long long)devrate + SRC_W < eng)
                    n++;
                if (!n)
                    break;
                for (int i = 0; i < n; i++) {
                    long long pos = (jw + i) * (long long)RATE;
                    for (int c = 0; c < 2; c++) {
                        float s = src_pick(eng_ring[c], pos / devrate, (unsigned)((pos % devrate) / src_g), eng_tab);
                        s = s > CLIP ? CLIP : s < -CLIP ? -CLIP : s;
                        unsigned k = (unsigned)i * play_ch + (unsigned)(c ? out_r : out_l);
                        if (play_16)
                            dev16[k] = (int16_t)(s * 32767.0f);
                        else
                            dev[k] = (int32_t)(s * 2147483392.0f);
                    }
                }
                snd_pcm_sframes_t w = snd_pcm_writei(pb, dev, (snd_pcm_uframes_t)n);
                if (w != n) {
                    static int told_write = 3;       /* the first few: what the card said */
                    if (told_write-- > 0)
                        fprintf(stderr, "audio: write %ld of %d at %u Hz: %s\n", (long)w, n, devrate,
                                w < 0 ? snd_strerror((int)w) : "short");
                    if (card_failed("write", w)) {
                        fatal = 1;
                        break;
                    }
                    restart();
                    jw = eng * devrate / RATE;       /* the stream starts again: the backlog is dropped */
                    queued = opt.outfill;
                    break;
                }
                jw += n;
            }
            if (fatal)
                break;
        }
        if (av.h)
            av_write(y);
    }
    return 0;
}

/* without a card: blocks of silence at the pace of one, for ms (0 = for good) */
static void idle(unsigned ms)
{
    float x[FRAMES] = { 0 }, y[2 * FRAMES];
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    for (unsigned n = 0; running && (!ms || n < ms * RATE / 1000u / FRAMES); n++) {
        block(x, y);
        next.tv_nsec += 1000000000L / RATE * FRAMES;
        if (next.tv_nsec >= 1000000000L)
            next.tv_nsec -= 1000000000L, next.tv_sec++;
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, 0);
    }
}

#define CONV_EXTRA 320                       /* device frames more in the buffer of a card at its own rate: the resampler's delay */

/* big: the buffer with CONV_EXTRA more (the card at its own rate; see open_pcm) */
static snd_pcm_t *open_pcm_n(const char *card, snd_pcm_stream_t dir, unsigned *channels, int *s16, int fill,
                             unsigned *rate, int big)
{
    char name[128];
    snd_pcm_t *h;
    snd_pcm_hw_params_t *hw;
    snd_pcm_sw_params_t *sw;
    snprintf(name, sizeof name, "hw:%s", card);
    int e = snd_pcm_open(&h, name, dir, 0);
    if (e < 0)
        goto fail_open;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_hw_params_any(h, hw);
    snd_pcm_uframes_t period = FRAMES, size = (snd_pcm_uframes_t)(FRAMES * opt.periods + (big ? CONV_EXTRA : 0));
    unsigned r = RATE;
    if (fill && dir == SND_PCM_STREAM_PLAYBACK)             /* room above the target, so a write does not block */
        size = (snd_pcm_uframes_t)((fill + FRAMES - 1) / FRAMES + 2) * FRAMES;
    *s16 = snd_pcm_hw_params_test_format(h, hw, SND_PCM_FORMAT_S32_LE) < 0;
    if ((e = snd_pcm_hw_params_set_access(h, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
        (e = snd_pcm_hw_params_set_format(h, hw, *s16 ? SND_PCM_FORMAT_S16_LE : SND_PCM_FORMAT_S32_LE)) < 0 ||
        (e = snd_pcm_hw_params_get_channels_max(hw, channels)) < 0 ||
        (e = snd_pcm_hw_params_set_channels(h, hw, *channels)) < 0 ||
        (e = snd_pcm_hw_params_set_rate_near(h, hw, &r, 0)) < 0 ||
        (e = snd_pcm_hw_params_set_period_size_near(h, hw, &period, 0)) < 0 ||
        (e = snd_pcm_hw_params_set_buffer_size_near(h, hw, &size)) < 0 || (e = snd_pcm_hw_params(h, hw)) < 0)
        goto fail;
    if (period != FRAMES || *channels > MAX_CH || (!rate && r != RATE)) {
        if (!told)
            fprintf(stderr, "%s: %u Hz, period %lu, %u channels: not what the effects need\n", name, r,
                    (unsigned long)period, *channels);
        told = 1;
        snd_pcm_close(h);
        return 0;
    }
    if (rate)
        *rate = r;
    if (dir == SND_PCM_STREAM_PLAYBACK && !fill)
        buffer = size;
    snd_pcm_sw_params_alloca(&sw);
    snd_pcm_sw_params_current(h, sw);
    snd_pcm_sw_params_set_start_threshold(h, sw, 0x7fffffff);
    snd_pcm_sw_params(h, sw);
    return h;
fail:
    snd_pcm_close(h);
fail_open:
    if (!told)
        fprintf(stderr, "%s: %s\n", name, snd_strerror(e));
    told = 1;
    return 0;
}

/* the card at RATE; rate != NULL: the card's own rate near RATE is taken (the main card may be at 44.1 kHz), and then
 * the buffer is bigger, so that the playback has frames while the resampler fills up */
static snd_pcm_t *open_pcm(const char *card, snd_pcm_stream_t dir, unsigned *channels, int *s16, int fill, unsigned *rate)
{
    unsigned r = RATE;
    snd_pcm_t *h = open_pcm_n(card, dir, channels, s16, fill, rate ? &r : NULL, 0);
    if (h && rate && r != RATE) {
        snd_pcm_close(h);
        h = open_pcm_n(card, dir, channels, s16, fill, &r, 1);
    }
    if (h && rate)
        *rate = r;
    return h;
}

static void card_close(void)
{
    av_close();
    if (pb)
        snd_pcm_close(pb);
    if (cp)
        snd_pcm_close(cp);
    pb = cp = 0;
    cap_ch = play_ch = 0;
    card_up = 0;
}

/* 1 = the card is open and set up; 0 = not there (yet) */
static int card_open(void)
{
    unsigned crate = RATE;
    devrate = RATE;
    pb = open_pcm(opt.outcard ? opt.outcard : opt.card, SND_PCM_STREAM_PLAYBACK, &play_ch, &play_16,
                  opt.outcard ? opt.outfill : 0, opt.outcard ? NULL : &devrate);
    cp = pb ? open_pcm(opt.card, SND_PCM_STREAM_CAPTURE, &cap_ch, &cap_16, 0, &crate) : 0;
    if (opt.outcard)
        devrate = crate;
    out_l = opt.out_l;
    out_r = opt.out_r;
    if (play_ch == 1)                                /* a card with one output: both sides on it */
        out_l = out_r = 0;
    if (pb && cp && !opt.outcard && crate != devrate && !told)
        fprintf(stderr, "audio: input at %u Hz, output at %u Hz\n", crate, devrate);
    if (!pb || !cp || (!opt.outcard && crate != devrate) || (unsigned)opt.in >= cap_ch ||
        (unsigned)out_l >= play_ch || (unsigned)out_r >= play_ch) {
        if (pb && cp && !told)
            fprintf(stderr, "audio: %u inputs and %u outputs\n", cap_ch, play_ch);
        if (pb && cp)
            told = 1;
        card_close();
        return 0;
    }
    told = 0;
    card_up = 1;
    xruns = 0;                                      /* a card that comes up starts its xruns count again (the panel's XRUNS) */
    if (opt.avcard && !opt.outcard) {               /* the same sound on the box's AV too; without it, as it is */
        av.h = open_pcm(opt.avcard, SND_PCM_STREAM_PLAYBACK, &av.ch, &av.s16, opt.outfill, NULL);
        if (av.h && av.ch < 2) {
            snd_pcm_close(av.h);
            av.h = 0;
        }
        memset(&av.rs, 0, sizeof av.rs);
        av.ratio = 1.0;
        av.queued = opt.outfill;
        av.sum = 0.0;
        av.qmin = 1L << 30;
        av.qmax = 0;
        if (av.h)
            printf("audio: also hw:%s %s, %lu frames queued, resampled\n", opt.avcard, av.s16 ? "S16" : "S32",
                   (unsigned long)opt.outfill);
    }
    char conv[48] = "";
    if (devrate != RATE) {
        src_g = gcd_u(devrate, RATE);
        src_table(cap_tab, devrate, RATE);
        src_table(eng_tab, RATE, devrate);
        snprintf(conv, sizeof conv, ", converted from %u Hz", devrate);
    }
    printf("audio: hw:%s %s, in %d; hw:%s %s, out %d %d, %lu frames queued%s%s\n", opt.card, cap_16 ? "S16" : "S32",
           opt.in + 1, opt.outcard ? opt.outcard : opt.card, play_16 ? "S16" : "S32", out_l + 1, out_r + 1,
           opt.outcard ? (unsigned long)opt.outfill : (unsigned long)buffer, opt.outcard ? ", resampled" : "", conv);
    return 1;
}

/* the card asked for by audio_switch, taken in this thread between two blocks (the card is closed by now) */
static void take_switch(void)
{
    if (!switch_asked)
        return;
    pthread_mutex_lock(&switch_lock);
    snprintf(card_name, sizeof card_name, "%s", want.card);
    opt.card = card_name;
    opt.in = want.in;
    opt.out_l = want.out_l;
    opt.out_r = want.out_r;
    switch_asked = 0;
    pthread_mutex_unlock(&switch_lock);
    printf("audio: card changed to hw:%s, in %d, out %d,%d\n", opt.card, opt.in + 1, opt.out_l + 1, opt.out_r + 1);
    /* the card just closed (a USB one) is given time to let go of its streams before it is opened again; without it,
       the same card reopened at once ran with xruns on the box (a restart of the program does not) */
    idle(500);
}

/* what the audio thread has to say about the card, for the main thread to send to the kernel log and the panel's log tab
   (their line has no lock); one writer, one reader, and one more than fits is dropped */
static struct { int level; char text[160]; } said[8];
static uint32_t said_in, said_out;

static void say(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(int level, const char *fmt, ...)
{
    uint32_t i = said_in;
    if (i - __atomic_load_n(&said_out, __ATOMIC_ACQUIRE) >= 8)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(said[i % 8].text, sizeof said[0].text, fmt, ap);
    va_end(ap);
    said[i % 8].level = level;
    __atomic_store_n(&said_in, i + 1, __ATOMIC_RELEASE);
}

static void *audio_thread(void *unused)
{
    unsigned pause = 0;                     /* ms before the card is opened again: longer each time it does not hold */
    (void)unused;
    if (!opt.card)
        idle(0);
    while (running) {
        take_switch();
        if (card_open()) {
            uint32_t from = blocks;
            uint64_t at = micros();
            say(6, "audio: card %s open", opt.card);
            card_loop(0);
            card_close();
            if (running && !switch_asked) {
                pause = blocks - from > 5 * STEADY || !pause ? 250 : pause < 2000 ? 2 * pause : 2000;
                const char *why = lost.got < 0 ? snd_strerror((int)lost.got) : "short";
                printf("audio: the card is gone after %u ms (%s: %s, %d in a row), waiting for it\n",
                       (unsigned)((micros() - at) / 1000u), lost.what, why, lost.n);
                say(4, "audio: card %s lost after %u ms (%s: %s, %d in a row, capture start %d ms), next try in %u ms", opt.card,
                    (unsigned)((micros() - at) / 1000u), lost.what, why, lost.n, warm_ms, pause);
                idle(pause);
            }
        } else {
            idle(1000);
        }
    }
    return 0;
}

/* the card and channels in use change, in place, after the block in progress (the main thread does not wait for it).
   0 = refused (no card, a name too long or channels below 1) */
int audio_switch(const char *card, int in, int out_l, int out_r)
{
    if (!card || !*card || strlen(card) >= sizeof want.card || in < 0 || out_l < 0 || out_r < 0)
        return 0;
    pthread_mutex_lock(&switch_lock);
    snprintf(want.card, sizeof want.card, "%s", card);
    want.in = in;
    want.out_l = out_l;
    want.out_r = out_r;
    switch_asked = 1;
    pthread_mutex_unlock(&switch_lock);
    return 1;
}

/* a card that is not there is told once, by open_pcm; not by the library at every try */
static void quiet(const char *file, int line, const char *function, int err, const char *fmt, ...)
{
    (void)file, (void)line, (void)function, (void)err, (void)fmt;
}

void audio_open(const struct audio_options *o)
{
    opt = *o;
    in_gain = opt.in_gain;
    out_gain = opt.out_gain;
    snd_lib_error_set_handler(quiet);
    if (opt.card && (opt.outcard || opt.avcard) && (opt.outfill < 80 || opt.outfill > 1024)) {
        fprintf(stderr, "audio: --outfill is 80 to 1024\n");
        exit(1);
    }
}

void audio_begin(void)
{
    pthread_attr_t a;
    struct sched_param p = { .sched_priority = opt.rt };
    cpu_set_t cpu;
    running = 1;
    pthread_attr_init(&a);
    CPU_ZERO(&cpu);
    CPU_SET(opt.cpu, &cpu);
    pthread_attr_setaffinity_np(&a, sizeof cpu, &cpu);
    pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&a, SCHED_FIFO);
    pthread_attr_setschedparam(&a, &p);
    void *(*loop)(void *) = audio_thread;
    if (pthread_create(&thread, &a, loop, 0)) {
        fprintf(stderr, "audio: no real-time thread on CPU %d, running without\n", opt.cpu);
        if (pthread_create(&thread, 0, loop, 0)) {
            perror("audio thread");
            exit(1);
        }
    }
    pthread_attr_destroy(&a);
}

void audio_end(void)
{
    running = 0;
    pthread_join(thread, 0);
    card_close();
}

void audio_late(void)
{
    for (; said_out != __atomic_load_n(&said_in, __ATOMIC_ACQUIRE); __atomic_store_n(&said_out, said_out + 1, __ATOMIC_RELEASE))
        kmsg(said[said_out % 8].level, "%s", said[said_out % 8].text);
    static uint32_t seen;
    if (late.n == seen)
        return;
    seen = late.n;
    printf("late block at %u ms: %u us (cpu %u us, %u faults, %u switches), %d ms after a write\n",
           (unsigned)late.at, (unsigned)late.took, (unsigned)late.cpu, (unsigned)late.faults, (unsigned)late.switches,
           flash_written_at() ? (int)(late.at - flash_written_at()) : -1);
}

void audio_report(void)
{
    printf("audio: %u blocks, %u xruns, worst block %u us of 1333\n", (unsigned)blocks, (unsigned)xruns,
           (unsigned)worst_us);
    worst_us = 0;
    if (opt.outcard && q_max) {
        printf("out queue: min %ld max %ld frames, clock %+.0f ppm\n", q_min, q_max, q_ppm);
        q_min = 1L << 30;
        q_max = 0;
    }
    if (av.h && av.qmax) {
        printf("av queue: min %ld max %ld frames, clock %+.0f ppm, %u xruns\n", av.qmin, av.qmax, av.ppm,
               (unsigned)av.xruns);
        av.qmin = 1L << 30;
        av.qmax = 0;
    }
    if (cap_ch) {                               /* dBFS; -99 = nothing */
        printf("levels:");
        for (unsigned c = 0; c <= cap_ch; c++) {
            unsigned at = c < cap_ch ? c : MAX_CH;
            float v = level[at];
            level[at] = 0.0f;
            float db = v > 1e-5f ? 20.0f * log10f(v) : -99.0f;
            if (c < cap_ch)
                printf(" c%u %.0f", c + 1, db);
            else
                printf("  sent %.0f", db);
        }
        printf("\n");
    }
}
