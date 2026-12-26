/*
 * platform/audio.h over the devices of a PC (audio_dev.h): waveod's engine at 44.1 or 48 kHz in blocks of 64 frames, in a
 * thread that stands for the pedal's DMA interrupt. Without a device a thread of its own is paced by the clock, on silence.
 *
 * The main loop takes the interrupt for one that stops it and never runs beside it. Both threads are therefore kept on
 * one CPU, the audio's at a real-time priority; where the system refuses that priority they run freely, which is said.
 */
#define _GNU_SOURCE
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <pmmintrin.h>
#include <xmmintrin.h>
#include "audio_dev.h"
#include "os.h"
#include "platform/cpu.h"
#include "platform/time.h"
#include "platform/audio.h"

static struct desktop_audio opt = { "", "", 0, 0, 0, 3, 1.0f, 1.0f };
static int cap_channels = 2, play_channels = 2;
static int mini;                                /* --audio miniaudio */
static const struct audio_dev *open_dev;        /* what the devices were opened with; 0 = none is open */
static int real_time;
static int stopped;                             /* asked to: the devices are left closed, free for other programs */
static char error[160];
static int started;                             /* the clock's thread exists, to be joined */
static volatile float peak_in, peak_out, worst;
static volatile int32_t channel_peak[2][DESKTOP_CHANNELS_MAX];
static audio_callback callback;
static pthread_t thread;
static pthread_mutex_t irq = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static volatile int running;
static volatile uint32_t blocks;

/* "interrupts off": the block waits for the main loop to be done */
uint32_t cpu_irq_disable(void) { pthread_mutex_lock(&irq); return 0; }
void cpu_irq_restore(uint32_t state) { pthread_mutex_unlock(&irq); }

static const struct audio_dev *dev_of(const struct desktop_audio *o)
{
#ifdef __linux__
    if (!mini)
        return &audio_alsa;
#endif
#ifdef WAVEOD_ASIO
    if (!strncmp(o->card, "asio:", 5) || !strncmp(o->out_card, "asio:", 5))
        return &audio_asio;
#endif
    return &audio_mini;
}

int desktop_cards(int output, struct desktop_card *list, int max)
{
#ifdef WAVEOD_ASIO
    const int n = audio_mini.cards(output, list, max);
    return n + audio_asio.cards(output, list + n, max - n);
#else
    return dev_of(&opt)->cards(output, list, max);
#endif
}

void desktop_audio_panel(void)
{
    if (open_dev && open_dev->panel)
        open_dev->panel();
}

void desktop_cards_names(char *out, size_t size)
{
#ifdef WAVEOD_ASIO
    audio_mini.names(out, size);
#else
    dev_of(&opt)->names(out, size);
#endif
}

void desktop_audio_options(const struct desktop_audio *o) { opt = *o; }
void desktop_audio_miniaudio(int on) { mini = on; }
void desktop_audio_current(struct desktop_audio *o) { *o = opt; }
const char *desktop_audio_error(void) { return error; }
int desktop_audio_running(void) { return running; }

int desktop_audio_gone(void)
{
    static uint32_t seen;
    static int still;
    static const char none[] = "no audio moves on the devices";
    if (!open_dev)
        return 0;
#ifdef __linux__
    const int looks = open_dev == &audio_alsa;  /* for this by itself */
#else
    const int looks = 0;
#endif
    if (!looks) {                               /* asked about once a second */
        still = blocks == seen ? still + 1 : 0;
        seen = blocks;
        if (still == 2)
            snprintf(error, sizeof error, "%s", none);
        else if (!still && !strcmp(error, none))
            error[0] = 0;
    }
    return open_dev->lost();
}

int desktop_audio_stopped(void) { return stopped; }
int desktop_audio_playing(void) { return running && open_dev; }

void desktop_audio_channels(int *in, int *out)
{
    *in = cap_channels;
    *out = play_channels;
}

int desktop_audio_channel_peaks(int who, float peaks[DESKTOP_CHANNELS_MAX])
{
    const int n = open_dev && opt.card[0] ? cap_channels : 0;
    for (int c = 0; c < n; c++) {
        peaks[c] = (float)channel_peak[who][c] / 2147483648.0f;
        channel_peak[who][c] = 0;
    }
    return n;
}

void desktop_audio_levels(float *in, float *out, float *worst_us)
{
    *in = peak_in;
    *out = peak_out;
    *worst_us = worst;
    peak_in = peak_out = worst = 0.0f;
}

static int32_t word(float v)
{
    return v >= 2147483520.0f ? INT32_MAX : v <= -2147483520.0f ? INT32_MIN : (int32_t)v;
}

/* which channels of the cards are the guitar and the two sides, of the devices just opened */
static int guitar, left, right, mono;

static void choose_channels(void)
{
    guitar = opt.in < cap_channels ? opt.in : 0, left = opt.out < play_channels ? opt.out : 0;
    right = left + 1 < play_channels ? left + 1 : left, mono = opt.out_mono || right == left;
}

/* a tail dying away: denormals cost a hundredfold */
static void no_denormals(void)
{
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
    _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
}

/* a block of the engine, from the input's channels (0 = no input) to the output's; those not chosen are left alone */
static void block(const int32_t *card_in, int32_t *card_out)
{
    static int32_t in[AUDIO_IN_WORDS * AUDIO_FRAMES], out[AUDIO_OUT_WORDS * AUDIO_FRAMES];
    for (int f = 0; card_in && f < AUDIO_FRAMES; f++)         /* every channel: which one has the guitar */
        for (int c = 0; c < cap_channels; c++) {
            const int32_t v = card_in[cap_channels * f + c], m = v == INT32_MIN ? INT32_MAX : v < 0 ? -v : v;
            if (m > channel_peak[0][c])
                channel_peak[0][c] = m;
            if (m > channel_peak[1][c])
                channel_peak[1][c] = m;
        }
    /* the guitar on the pedal's differential input, (ADC0 R - ADC0 L) / 2; FX return and AUX IN silent */
    for (int f = 0; f < AUDIO_FRAMES; f++) {
        int32_t g = card_in ? word((float)card_in[cap_channels * f + guitar] * opt.in_gain) : 0;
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
    for (int f = 0; f < AUDIO_FRAMES; f++) {
        float l = (float)out[AUDIO_OUT_WORDS * f] * opt.out_gain;
        float r = (float)out[AUDIO_OUT_WORDS * f + 2] * opt.out_gain;
        if (mono) {
            card_out[play_channels * f + left] = word(0.5f * (l + r));
        } else {
            card_out[play_channels * f + left] = word(l);
            card_out[play_channels * f + right] = word(r);
        }
    }
}

/* once, on the thread that is to run the engine */
static void take_thread(void)
{
    choose_channels();
    no_denormals();
    if (real_time)
        os_engine_here();
}

/* no device: a block each time its samples would have come */
static void *clock_loop(void *unused)
{
    static int32_t nowhere[DESKTOP_CHANNELS_MAX * AUDIO_FRAMES];
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    int64_t next = (int64_t)now.tv_sec * 1000000000 + now.tv_nsec;
    take_thread();
    while (running) {
        next += (int64_t)1000000000 * AUDIO_FRAMES / AUDIO_RATE;
        clock_gettime(CLOCK_MONOTONIC, &now);
        const int64_t left = next - ((int64_t)now.tv_sec * 1000000000 + now.tv_nsec);
        if (left > 1000)
            usleep((useconds_t)(left / 1000));
        block(0, nowhere);
    }
    return 0;
}

int audio_start(audio_callback cb)
{
    callback = cb;
    real_time = !os_engine_cpu();
    running = 1;
    if (!stopped && (opt.card[0] || opt.out_card[0])) {
        const struct audio_dev *dev = dev_of(&opt);
        if (dev->open(&opt, &cap_channels, &play_channels, block, take_thread, error, sizeof error)) {
            fprintf(stderr, "audio: %s\n", error);
            running = 0;
            return -1;
        }
        open_dev = dev;
    } else {
        started = !pthread_create(&thread, 0, clock_loop, 0);
        if (!started) {
            running = 0;
            return -1;
        }
    }
    if (real_time)
        os_main_here();
    else
        fprintf(stderr, "audio: no real-time priority (see /etc/security/limits.conf): expect dropouts under load\n");
    return 0;
}

void desktop_audio_end(void)
{
    running = 0;
    if (started)
        pthread_join(thread, 0);
    started = 0;
    if (open_dev)
        open_dev->close();
    open_dev = 0;
}

/* the engine goes on either way, with the devices of the options or, stopped or failing, without any */
static void restart(void)
{
    desktop_audio_end();
    error[0] = 0;
    if (audio_start(callback)) {                /* the editor and the presets keep working without it */
        const struct desktop_audio asked = opt;
        opt.card[0] = opt.out_card[0] = 0;
        cap_channels = play_channels = 2;
        audio_start(callback);
        opt = asked;                            /* what was asked for stays chosen */
    }
}

void desktop_audio_apply(const struct desktop_audio *o)
{
    const int same = !strcmp(o->card, opt.card) && !strcmp(o->out_card, opt.out_card) && o->in == opt.in &&
                     o->out == opt.out && o->out_mono == opt.out_mono && o->periods == opt.periods && running;
    if (same) {                                 /* single floats: the thread takes them at its next block */
        opt.in_gain = o->in_gain;
        opt.out_gain = o->out_gain;
        return;
    }
    if (stopped) {                              /* kept for the start; the new card's channels to choose from */
        if (strcmp(o->card, opt.card))
            cap_channels = dev_of(o)->channels(o->card, 0);
        if (strcmp(o->out_card, opt.out_card))
            play_channels = dev_of(o)->channels(o->out_card, 1);
        opt = *o;
        return;
    }
    opt = *o;
    restart();
}

void desktop_audio_reopen(const char *absent)
{
    if (stopped)
        return;
    restart();
    if (absent)
        snprintf(error, sizeof error, "%s", absent);
    if (open_dev)
        open_dev->lost();                       /* what it said was of before */
}

void desktop_audio_stop(int stop)
{
    stopped = stop;
    restart();
}

int audio_streaming(void) { return running; }
uint32_t audio_blocks(void) { return blocks; }

uint32_t audio_late_blocks(void)
{
    uint32_t n = audio_mini.late();
#ifdef __linux__
    n += audio_alsa.late();
#endif
#ifdef WAVEOD_ASIO
    n += audio_asio.late();
#endif
    return n;
}

void audio_set_input_mode(int mode) {}
void audio_tx_timing(struct audio_tx_timing *out, int reset) { memset(out, 0, sizeof *out); }
