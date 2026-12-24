/*
 * platform/audio.h over ALSA: waveod's engine at 44.1 kHz in blocks of 64 frames, in a thread of its own that stands for
 * the pedal's DMA interrupt. Without a card the thread is paced by the clock, on silence.
 *
 * The main loop takes the interrupt for one that stops it and never runs beside it. Both threads are therefore kept on
 * one CPU, the audio's at a real-time priority; where the system refuses that priority they run freely, which is said.
 */
#define _GNU_SOURCE
#include <alsa/asoundlib.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <pmmintrin.h>
#include <xmmintrin.h>
#include "desktop.h"
#include "platform/audio.h"
#include "platform/cpu.h"
#include "platform/time.h"

#define RT_PRIORITY 70

static struct desktop_audio opt = { "", 0, 3, 1.0f, 1.0f };
static char error[160];
static int started;                             /* the thread exists, to be joined */
static volatile float peak_in, peak_out, worst;
static snd_pcm_t *cap, *play;
static audio_callback callback;
static pthread_t thread;
static pthread_mutex_t irq = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static volatile int running;
static volatile uint32_t blocks, late;

/* "interrupts off": the block waits for the main loop to be done */
uint32_t cpu_irq_disable(void) { pthread_mutex_lock(&irq); return 0; }
void cpu_irq_restore(uint32_t state) { pthread_mutex_unlock(&irq); }

void desktop_audio_options(const struct desktop_audio *o) { opt = *o; }
void desktop_audio_current(struct desktop_audio *o) { *o = opt; }
const char *desktop_audio_error(void) { return error; }
int desktop_audio_running(void) { return running; }

void desktop_audio_levels(float *in, float *out, float *worst_us)
{
    *in = peak_in;
    *out = peak_out;
    *worst_us = worst;
    peak_in = peak_out = worst = 0.0f;
}

static snd_pcm_t *open_pcm(snd_pcm_stream_t dir)
{
    char name[256];
    snd_pcm_t *h;
    if (!strncmp(opt.card, "pcm:", 4))          /* a device of ALSA's as it is (pcm:default, through the desktop's mixer) */
        snprintf(name, sizeof name, "%s", opt.card + 4);
    else if (!strncmp(opt.card, "pulse:", 6)) {     /* "pulse:OUTPUT,INPUT": the sound server's devices */
        const char *comma = strchr(opt.card, ',');
        if (dir == SND_PCM_STREAM_PLAYBACK)
            snprintf(name, sizeof name, "pulse:DEVICE=%.*s", (int)(comma ? comma - opt.card - 6 : 200), opt.card + 6);
        else
            snprintf(name, sizeof name, "pulse:DEVICE=%s", comma ? comma + 1 : "");
    } else
        snprintf(name, sizeof name, "plughw:%s", opt.card);
    unsigned us = (unsigned)(1000000ull * AUDIO_FRAMES * (unsigned)opt.periods / AUDIO_RATE);
    int e = snd_pcm_open(&h, name, dir, 0);
    if (!e && (e = snd_pcm_set_params(h, SND_PCM_FORMAT_S32_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, AUDIO_RATE, 1, us)))
        snd_pcm_close(h);
    if (e) {
        snprintf(error, sizeof error, "%.90s (%s): %s", name, dir == SND_PCM_STREAM_CAPTURE ? "input" : "output",
                 snd_strerror(e));
        fprintf(stderr, "audio: %s\n", error);
        return 0;
    }
    return h;
}

static int32_t word(float v)
{
    return v >= 2147483520.0f ? INT32_MAX : v <= -2147483520.0f ? INT32_MIN : (int32_t)v;
}

static void *loop(void *unused)
{
    static int32_t card_in[2 * AUDIO_FRAMES], card_out[2 * AUDIO_FRAMES];
    static int32_t in[AUDIO_IN_WORDS * AUDIO_FRAMES], out[AUDIO_OUT_WORDS * AUDIO_FRAMES];
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);            /* a tail dying away: denormals cost a hundredfold */
    _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    if (play)                                   /* the output's buffer ahead of the first block */
        for (int i = 0; i < opt.periods - 1; i++)
            snd_pcm_writei(play, card_out, AUDIO_FRAMES);
    while (running) {
        if (cap) {
            snd_pcm_sframes_t n = snd_pcm_readi(cap, card_in, AUDIO_FRAMES);
            if (n != AUDIO_FRAMES) {
                late++;
                if (n < 0 && snd_pcm_recover(cap, (int)n, 1) < 0)
                    break;
                continue;
            }
        } else {
            next.tv_nsec += 1000000000L / AUDIO_RATE * AUDIO_FRAMES;
            if (next.tv_nsec >= 1000000000L)
                next.tv_nsec -= 1000000000L, next.tv_sec++;
            clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, 0);
        }
        /* the guitar on the pedal's differential input, (ADC0 R - ADC0 L) / 2; FX return and AUX IN silent */
        for (int f = 0; f < AUDIO_FRAMES; f++) {
            int32_t g = cap ? word((float)card_in[2 * f + opt.in] * opt.in_gain) : 0;
            in[AUDIO_IN_WORDS * f + 3] = g;
            in[AUDIO_IN_WORDS * f] = g == INT32_MIN ? INT32_MAX : -g;
        }
        uint32_t t0 = time_cycles();                        /* nanoseconds (hw.c) */
        pthread_mutex_lock(&irq);
        callback(in, out, AUDIO_FRAMES);
        pthread_mutex_unlock(&irq);
        float us = (float)(time_cycles() - t0) / 1000.0f;
        if (us > worst)
            worst = us;
        for (int f = 0; f < AUDIO_FRAMES; f++) {
            float i = fabsf((float)in[AUDIO_IN_WORDS * f + 3] / 2147483648.0f);
            float o = fabsf((float)out[AUDIO_OUT_WORDS * f] / 2147483648.0f * opt.out_gain);
            if (i > peak_in)
                peak_in = i;
            if (o > peak_out)
                peak_out = o;
        }
        blocks++;
        if (play) {
            for (int f = 0; f < AUDIO_FRAMES; f++) {
                card_out[2 * f] = word((float)out[AUDIO_OUT_WORDS * f] * opt.out_gain);
                card_out[2 * f + 1] = word((float)out[AUDIO_OUT_WORDS * f + 2] * opt.out_gain);
            }
            snd_pcm_sframes_t n = snd_pcm_writei(play, card_out, AUDIO_FRAMES);
            if (n < 0) {
                late++;
                if (snd_pcm_recover(play, (int)n, 1) < 0)
                    break;
            }
        }
    }
    if (running) {
        snprintf(error, sizeof error, "the card stopped");
        fprintf(stderr, "audio: %s\n", error);
    }
    running = 0;
    return 0;
}

int audio_start(audio_callback cb)
{
    callback = cb;
    if (opt.card[0]) {
        cap = open_pcm(SND_PCM_STREAM_CAPTURE);
        play = open_pcm(SND_PCM_STREAM_PLAYBACK);
        if (!cap || !play) {
            desktop_audio_end();
            return -1;
        }
    }
    running = 1;
    cpu_set_t one;
    CPU_ZERO(&one);
    CPU_SET(sched_getcpu(), &one);
    struct sched_param rt = { .sched_priority = RT_PRIORITY };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
    pthread_attr_setschedparam(&attr, &rt);
    pthread_attr_setaffinity_np(&attr, sizeof one, &one);
    if (pthread_create(&thread, &attr, loop, 0) == 0) {
        sched_setaffinity(0, sizeof one, &one);
    } else {
        fprintf(stderr, "audio: no real-time priority (see /etc/security/limits.conf): expect dropouts under load\n");
        if (pthread_create(&thread, 0, loop, 0)) {
            running = 0;
            return -1;
        }
    }
    pthread_attr_destroy(&attr);
    started = 1;
    return 0;
}

void desktop_audio_end(void)
{
    running = 0;
    if (started) {
        pthread_join(thread, 0);
        started = 0;
    }
    if (cap)
        snd_pcm_close(cap);
    if (play)
        snd_pcm_close(play);
    cap = play = 0;
}

void desktop_audio_apply(const struct desktop_audio *o)
{
    int reopen = strcmp(o->card, opt.card) || o->in != opt.in || o->periods != opt.periods || !running;
    if (!reopen) {                              /* single floats: the thread takes them at its next block */
        opt.in_gain = o->in_gain;
        opt.out_gain = o->out_gain;
        return;
    }
    desktop_audio_end();
    opt = *o;
    error[0] = 0;
    if (audio_start(callback)) {                /* the editor and the presets keep working without it */
        opt.card[0] = 0;
        audio_start(callback);
        snprintf(opt.card, sizeof opt.card, "%s", o->card);     /* what was asked for stays chosen */
    }
}

int audio_streaming(void) { return running; }
uint32_t audio_blocks(void) { return blocks; }
uint32_t audio_late_blocks(void) { return late; }
void audio_set_input_mode(int mode) {}
void audio_tx_timing(struct audio_tx_timing *out, int reset) { memset(out, 0, sizeof *out); }
