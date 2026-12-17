/*
 * The converters: ALSA capture and playback of one card, linked, 64 frames a period, in a SCHED_FIFO thread. The
 * ALSA set-up and the restart after an xrun are those of linux-gp150/scripts/kvm32/gpchain.c, proven on the box.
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "board/gp150/board.h"
#include <sys/resource.h>
#include "linux.h"
#include "platform/time.h"

#define RATE    48000
#define FRAMES  FX_FRAMES
#define RAMP    0.01f               /* per sample, as the pedal: about 2 ms */
#define CLIP    1.0f
#define MAX_CH  32

static struct audio_options opt;
static snd_pcm_t *pb, *cp;
static unsigned cap_ch, play_ch;
static snd_pcm_uframes_t buffer;
static pthread_t thread;
static volatile int running, muted, mono_r;
static volatile float volume = 1.0f, peak_in, peak_out;
static volatile uint32_t blocks, xruns, worst_us, recent_us;
static float level[MAX_CH + 1];      /* peaks since the last report: each input of the card, then what is sent */
static uint32_t turn;               /* odd while the effects run */
/* the last late block (over LATE_US), for the main thread to print */
#define LATE_US 1000
static volatile struct { uint32_t n, at, took, cpu, faults, switches; } late;

void audio_mute(int on) { muted = on; }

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
        float v = x[f] * opt.in_gain;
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
    float gain = opt.out_gain * volume;
    for (int f = 0; f < FRAMES; f++) {
        fade += ((muted ? 0.0f : 1.0f) - fade) * RAMP;
        for (int c = 0; c < 2; c++) {
            float v = io[2 * f + c] * gain * fade;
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

static void restart(void)
{
    static int32_t zero[FRAMES * MAX_CH];
    snd_pcm_drop(pb);
    snd_pcm_drop(cp);
    snd_pcm_prepare(pb);
    snd_pcm_prepare(cp);
    for (snd_pcm_uframes_t done = 0; done < buffer; done += FRAMES)
        snd_pcm_writei(pb, zero, buffer - done < FRAMES ? buffer - done : FRAMES);
    snd_pcm_start(cp);
}

static void *card_loop(void *unused)
{
    static int32_t in[FRAMES * MAX_CH], out[FRAMES * MAX_CH];
    float x[FRAMES], y[2 * FRAMES];
    int failures = 0;
    (void)unused;
    restart();
    while (running) {
        snd_pcm_sframes_t r = snd_pcm_readi(cp, in, FRAMES);
        if (r != FRAMES) {
            xruns++;
            if (++failures > 50)
                break;
            restart();
            continue;
        }
        for (int f = 0; f < FRAMES; f++)
            for (unsigned c = 0; c < cap_ch; c++) {
                float v = fabsf((float)in[f * cap_ch + c] * (1.0f / 2147483648.0f));
                if (v > level[c])
                    level[c] = v;
            }
        for (int f = 0; f < FRAMES; f++)
            x[f] = (float)in[f * cap_ch + (unsigned)opt.in] * (1.0f / 2147483648.0f);
        block(x, y);
        for (int f = 0; f < 2 * FRAMES; f++)
            if (fabsf(y[f]) > level[MAX_CH])
                level[MAX_CH] = fabsf(y[f]);
        for (int f = 0; f < FRAMES; f++) {
            out[f * play_ch + (unsigned)opt.out_l] = (int32_t)(y[2 * f] * 2147483392.0f);
            out[f * play_ch + (unsigned)opt.out_r] = (int32_t)(y[2 * f + 1] * 2147483392.0f);
        }
        if (snd_pcm_writei(pb, out, FRAMES) != FRAMES) {
            xruns++;
            if (++failures > 50)
                break;
            restart();
        } else if (!(blocks % 7500)) {
            failures = 0;
        }
    }
    if (running) {
        fprintf(stderr, "audio: the card stopped\n");
        exit(1);
    }
    return 0;
}

/* without a card: blocks of silence at the pace of one */
static void *null_loop(void *unused)
{
    float x[FRAMES] = { 0 }, y[2 * FRAMES];
    struct timespec next;
    (void)unused;
    clock_gettime(CLOCK_MONOTONIC, &next);
    while (running) {
        block(x, y);
        next.tv_nsec += 1000000000L / RATE * FRAMES;
        if (next.tv_nsec >= 1000000000L)
            next.tv_nsec -= 1000000000L, next.tv_sec++;
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, 0);
    }
    return 0;
}

static snd_pcm_t *open_pcm(snd_pcm_stream_t dir, unsigned *channels)
{
    char name[128];
    snd_pcm_t *h;
    snd_pcm_hw_params_t *hw;
    snd_pcm_sw_params_t *sw;
    snprintf(name, sizeof name, "hw:%s", opt.card);
    int e = snd_pcm_open(&h, name, dir, 0);
    if (e < 0)
        goto fail;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_hw_params_any(h, hw);
    snd_pcm_uframes_t period = FRAMES, size = (snd_pcm_uframes_t)(FRAMES * opt.periods);
    unsigned rate = RATE;
    if ((e = snd_pcm_hw_params_set_access(h, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
        (e = snd_pcm_hw_params_set_format(h, hw, SND_PCM_FORMAT_S32_LE)) < 0 ||
        (e = snd_pcm_hw_params_get_channels_max(hw, channels)) < 0 ||
        (e = snd_pcm_hw_params_set_channels(h, hw, *channels)) < 0 ||
        (e = snd_pcm_hw_params_set_rate_near(h, hw, &rate, 0)) < 0 ||
        (e = snd_pcm_hw_params_set_period_size_near(h, hw, &period, 0)) < 0 ||
        (e = snd_pcm_hw_params_set_buffer_size_near(h, hw, &size)) < 0 || (e = snd_pcm_hw_params(h, hw)) < 0)
        goto fail;
    if (rate != RATE || period != FRAMES || *channels > MAX_CH) {
        fprintf(stderr, "%s: %u Hz, period %lu, %u channels: not what the effects need\n", name, rate,
                (unsigned long)period, *channels);
        exit(1);
    }
    if (dir == SND_PCM_STREAM_PLAYBACK)
        buffer = size;
    snd_pcm_sw_params_alloca(&sw);
    snd_pcm_sw_params_current(h, sw);
    snd_pcm_sw_params_set_start_threshold(h, sw, 0x7fffffff);
    snd_pcm_sw_params(h, sw);
    return h;
fail:
    fprintf(stderr, "%s: %s\n", name, snd_strerror(e));
    exit(1);
}

void audio_open(const struct audio_options *o)
{
    opt = *o;
    if (!opt.card)
        return;
    pb = open_pcm(SND_PCM_STREAM_PLAYBACK, &play_ch);
    cp = open_pcm(SND_PCM_STREAM_CAPTURE, &cap_ch);
    if ((unsigned)opt.in >= cap_ch || (unsigned)opt.out_l >= play_ch || (unsigned)opt.out_r >= play_ch) {
        fprintf(stderr, "audio: %u inputs and %u outputs\n", cap_ch, play_ch);
        exit(1);
    }
    snd_pcm_link(pb, cp);
    printf("audio: hw:%s, in %d, out %d %d, %lu frames queued\n", opt.card, opt.in + 1, opt.out_l + 1,
           opt.out_r + 1, (unsigned long)buffer);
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
    void *(*loop)(void *) = opt.card ? card_loop : null_loop;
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
    if (opt.card) {
        snd_pcm_close(pb);
        snd_pcm_close(cp);
    }
}

void audio_late(void)
{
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
