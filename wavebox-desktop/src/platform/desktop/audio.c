/*
 * platform/audio.h over ALSA, or over miniaudio when asked (audio_mini.c): waveod's engine at 44.1 kHz in blocks of 64 frames, in a thread of its own that stands for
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
#include <unistd.h>
#include <pmmintrin.h>
#include <xmmintrin.h>
#include "audio_mini.h"
#include "desktop.h"
#include "platform/audio.h"
#include "platform/cpu.h"
#include "platform/time.h"

#define RT_PRIORITY 70
#define BUFFER_BLOCKS 16        /* the devices' buffers: room to be late in; the delay is what is kept in the output's */
#define WAIT_MS     100
#define STALL_WAITS 5           /* this many waits with nothing moving: the streams are started again */
#define RETRIES     3           /* restarts in a row at once; after them, one every RETRY_MS: a sick USB card is not hammered */
#define RETRY_MS    2000

static struct desktop_audio opt = { "", "", 0, 0, 0, 3, 1.0f, 1.0f };
static int cap_channels = 2, play_channels = 2;
static volatile int gone;
static int stopped;                             /* asked to: the devices are left closed, free for other programs */
static char error[160];
static int started;                             /* the thread exists, to be joined */
static volatile float peak_in, peak_out, worst;
static volatile int32_t channel_peak[2][DESKTOP_CHANNELS_MAX];
static snd_pcm_t *cap, *play;
static int mini, mini_open_now;                 /* the devices through miniaudio (audio_mini.c), and they are open */
static cpu_set_t engine_cpu;                    /* the CPU of the main loop and the engine */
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
void desktop_audio_miniaudio(int on) { mini = on; }

int desktop_audio_gone(void)
{
    static uint32_t seen;
    static int still;
    if (mini_open_now) {                        /* asked once a second: audio.c's own loop looks for this by itself */
        still = blocks == seen ? still + 1 : 0;
        seen = blocks;
        if (still == 2)
            snprintf(error, sizeof error, "no audio moves on the devices");
        else if (!still && !strncmp(error, "no audio moves", 14))
            error[0] = 0;
    }
    const int was = gone || (mini_open_now && mini_lost());
    gone = 0;
    return was;
}

int desktop_audio_stopped(void) { return stopped; }
int desktop_audio_playing(void) { return running && (cap || play || mini_open_now); }

void desktop_audio_channels(int *in, int *out)
{
    *in = cap_channels;
    *out = play_channels;
}

int desktop_audio_channel_peaks(int who, float peaks[DESKTOP_CHANNELS_MAX])
{
    const int n = cap || (mini_open_now && opt.card[0]) ? cap_channels : 0;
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

/* every channel a card has, so any of them can be chosen; 2 when it does not say (busy) */
static int channels_of(const char *card, snd_pcm_stream_t dir)
{
    char name[220];
    unsigned n = 2;
    snd_pcm_t *h;
    snd_pcm_hw_params_t *p;
    snd_pcm_hw_params_alloca(&p);
    snprintf(name, sizeof name, "hw:%s", card);
    if (snd_pcm_open(&h, name, dir, SND_PCM_NONBLOCK))
        return 2;
    if (snd_pcm_hw_params_any(h, p) < 0 || snd_pcm_hw_params_get_channels_max(p, &n) < 0)
        n = 2;
    snd_pcm_close(h);
    return n < 2 ? 2 : n > DESKTOP_CHANNELS_MAX ? DESKTOP_CHANNELS_MAX : (int)n;
}

/* a direct card's channels; 2 for none and for what is not a card's name */
static int card_channels(const char *card, snd_pcm_stream_t dir)
{
    return card[0] && strncmp(card, "pcm:", 4) && strncmp(card, "pulse:", 6) ? channels_of(card, dir) : 2;
}

/* a period of `period` frames and a roomy buffer */
static int configure_period(snd_pcm_t *h, unsigned channels, snd_pcm_uframes_t period)
{
    snd_pcm_hw_params_t *hw;
    snd_pcm_hw_params_alloca(&hw);
    unsigned rate = AUDIO_RATE;
    snd_pcm_uframes_t buffer = BUFFER_BLOCKS * AUDIO_FRAMES;
    int e;
    if ((e = snd_pcm_hw_params_any(h, hw)) < 0 ||
        (e = snd_pcm_hw_params_set_rate_resample(h, hw, 1)) < 0 ||
        (e = snd_pcm_hw_params_set_access(h, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
        (e = snd_pcm_hw_params_set_format(h, hw, SND_PCM_FORMAT_S32_LE)) < 0 ||
        (e = snd_pcm_hw_params_set_channels(h, hw, channels)) < 0 ||
        (e = snd_pcm_hw_params_set_rate_near(h, hw, &rate, 0)) < 0 ||
        (e = snd_pcm_hw_params_set_period_size(h, hw, period, 0)) < 0 ||
        (e = snd_pcm_hw_params_set_buffer_size_near(h, hw, &buffer)) < 0 ||
        (e = snd_pcm_hw_params(h, hw)) < 0)
        return e;
    return rate == AUDIO_RATE ? 0 : -EINVAL;
}

/* the smallest period from a block's 64 frames that the device takes (ALSA's rate conversion refuses some, 64 among
   them on some cards), and the output starting once it holds opt.periods blocks */
static int configure(snd_pcm_t *h, snd_pcm_stream_t dir, unsigned channels)
{
    int e = -EINVAL;
    for (snd_pcm_uframes_t period = AUDIO_FRAMES; e < 0 && period <= 8 * AUDIO_FRAMES; period++)
        e = configure_period(h, channels, period);
    if (e < 0)
        return e;
    snd_pcm_sw_params_t *sw;
    snd_pcm_sw_params_alloca(&sw);
    if ((e = snd_pcm_sw_params_current(h, sw)) < 0 ||
        (e = snd_pcm_sw_params_set_avail_min(h, sw, AUDIO_FRAMES)) < 0 ||
        (e = snd_pcm_sw_params_set_start_threshold(h, sw, dir == SND_PCM_STREAM_PLAYBACK ?
                                                   (snd_pcm_uframes_t)opt.periods * AUDIO_FRAMES : 1)) < 0)
        return e;
    return snd_pcm_sw_params(h, sw);
}

static snd_pcm_t *open_pcm(const char *card, snd_pcm_stream_t dir, int *channels)
{
    char name[256];
    snd_pcm_t *h;
    *channels = 2;
    if (!strncmp(card, "pcm:", 4))              /* a device of ALSA's as it is (pcm:default, through the desktop's mixer) */
        snprintf(name, sizeof name, "%s", card + 4);
    else if (!strncmp(card, "pulse:", 6))       /* the sound server's: it maps our two channels onto the device */
        snprintf(name, sizeof name, "pulse:DEVICE=%s", card + 6);
    else {
        snprintf(name, sizeof name, "plughw:%s", card);
        *channels = channels_of(card, dir);
    }
    int e = snd_pcm_open(&h, name, dir, 0);
    if (!e) {
        for (;;) {
            e = configure(h, dir, (unsigned)*channels);
            if (!e || *channels == 2)
                break;
            *channels = 2;                      /* a card that does not take them all at once */
        }
        if (e)
            snd_pcm_close(h);
    }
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

/* both streams from a clean start: the output with its delay in silence, then the input running */
static void start_streams(const int32_t *silence)
{
    if (play) {
        snd_pcm_drop(play);
        snd_pcm_prepare(play);
        for (int i = 0; i < opt.periods; i++)
            snd_pcm_writei(play, silence, AUDIO_FRAMES);
    }
    if (cap) {
        snd_pcm_drop(cap);
        snd_pcm_prepare(cap);
        snd_pcm_start(cap);
    }
}

/* after a broken or stalled stream; `fails` counts the restarts since a block last went through */
static void restart_streams(const int32_t *silence, int *fails)
{
    late++;
    if (++*fails > RETRIES)
        for (int ms = 0; running && ms < RETRY_MS; ms += WAIT_MS)
            usleep(WAIT_MS * 1000);
    if (running)
        start_streams(silence);
}

/* waits until a block can be moved, never for long, so the thread can always be told to end. 0 = it can; -1 = the
   stream broke, stalled, or the thread is to end */
static int block_ready(snd_pcm_t *h, const char *which)
{
    for (int waits = 0; running; ) {
        snd_pcm_sframes_t n = snd_pcm_avail_update(h);
        if (n >= AUDIO_FRAMES)
            return 0;
        if (n < 0) {
            if (n == -ENODEV)
                gone = 1;
            return -1;
        }
        if (snd_pcm_wait(h, WAIT_MS) == 0 && ++waits == STALL_WAITS) {
            snprintf(error, sizeof error, "no audio moves on the %s device", which);
            fprintf(stderr, "audio: %s\n", error);
            return -1;
        }
    }
    return -1;
}

/* which channels of the cards are the guitar and the two sides, for the devices just opened */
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

static void *loop(void *unused)
{
    static int32_t card_in[DESKTOP_CHANNELS_MAX * AUDIO_FRAMES], card_out[DESKTOP_CHANNELS_MAX * AUDIO_FRAMES];
    static const int32_t silence[DESKTOP_CHANNELS_MAX * AUDIO_FRAMES];
    memset(card_out, 0, sizeof card_out);                  /* the channels not chosen stay silent */
    no_denormals();
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    int fails = 0;
    start_streams(silence);
    while (running) {
        if (cap) {
            if (block_ready(cap, "input") || snd_pcm_readi(cap, card_in, AUDIO_FRAMES) != AUDIO_FRAMES) {
                if (running)
                    restart_streams(silence, &fails);
                continue;
            }
        } else if (!play) {                     /* an output alone paces itself */
            next.tv_nsec += 1000000000L / AUDIO_RATE * AUDIO_FRAMES;
            if (next.tv_nsec >= 1000000000L)
                next.tv_nsec -= 1000000000L, next.tv_sec++;
            clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, 0);
        }
        block(cap ? card_in : 0, card_out);
        if (play) {
            if (block_ready(play, "output") || snd_pcm_writei(play, card_out, AUDIO_FRAMES) != AUDIO_FRAMES) {
                if (running)
                    restart_streams(silence, &fails);
            } else {
                fails = 0;
                if (error[0])
                    error[0] = 0;               /* it came back */
            }
        }
    }
    running = 0;
    return 0;
}

/* a thread at the engine's priority, on its CPU; 0 = the system lets it */
static int engine_thread(void *(*body)(void *))
{
    struct sched_param rt = { .sched_priority = RT_PRIORITY };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
    pthread_attr_setschedparam(&attr, &rt);
    pthread_attr_setaffinity_np(&attr, sizeof engine_cpu, &engine_cpu);
    const int e = pthread_create(&thread, &attr, body, 0);
    pthread_attr_destroy(&attr);
    return e;
}

static void *nothing(void *unused) { return 0; }
static volatile int real_time;

/* miniaudio's thread becomes the engine's: as engine_thread makes it */
static void take_thread(void)
{
    const struct sched_param rt = { .sched_priority = RT_PRIORITY };
    no_denormals();
    if (real_time) {
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &rt);
        pthread_setaffinity_np(pthread_self(), sizeof engine_cpu, &engine_cpu);
    }
}

static int start_mini(void)
{
    cap_channels = card_channels(opt.card, SND_PCM_STREAM_CAPTURE);
    play_channels = card_channels(opt.out_card, SND_PCM_STREAM_PLAYBACK);
    choose_channels();
    real_time = !engine_thread(nothing);        /* whether it may, before a device runs the engine */
    if (real_time)
        pthread_join(thread, 0);
    running = 1;
    if (mini_open(&opt, cap_channels, play_channels, block, take_thread, error, sizeof error)) {
        fprintf(stderr, "audio: %s\n", error);
        running = 0;
        return -1;
    }
    mini_open_now = 1;
    return 0;
}

int audio_start(audio_callback cb)
{
    const int devices = !stopped && (opt.card[0] || opt.out_card[0]);
    callback = cb;
    CPU_ZERO(&engine_cpu);
    CPU_SET(sched_getcpu(), &engine_cpu);
    if (mini && devices) {
        if (start_mini())
            return -1;
        if (real_time)
            sched_setaffinity(0, sizeof engine_cpu, &engine_cpu);
    } else {
        if (devices &&
            ((opt.card[0] && !(cap = open_pcm(opt.card, SND_PCM_STREAM_CAPTURE, &cap_channels))) ||
             (opt.out_card[0] && !(play = open_pcm(opt.out_card, SND_PCM_STREAM_PLAYBACK, &play_channels))))) {
            desktop_audio_end();
            return -1;
        }
        choose_channels();
        running = 1;
        real_time = !engine_thread(loop);
        if (real_time) {
            sched_setaffinity(0, sizeof engine_cpu, &engine_cpu);
        } else if (pthread_create(&thread, 0, loop, 0)) {
            running = 0;
            return -1;
        }
        started = 1;
    }
    if (!real_time)
        fprintf(stderr, "audio: no real-time priority (see /etc/security/limits.conf): expect dropouts under load\n");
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
    if (mini_open_now)
        mini_close();
    mini_open_now = 0;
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
            cap_channels = card_channels(o->card, SND_PCM_STREAM_CAPTURE);
        if (strcmp(o->out_card, opt.out_card))
            play_channels = card_channels(o->out_card, SND_PCM_STREAM_PLAYBACK);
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
    gone = 0;
}

void desktop_audio_stop(int stop)
{
    stopped = stop;
    restart();
}

int audio_streaming(void) { return running; }
uint32_t audio_blocks(void) { return blocks; }
uint32_t audio_late_blocks(void) { return late + mini_late(); }
void audio_set_input_mode(int mode) {}
void audio_tx_timing(struct audio_tx_timing *out, int reset) { memset(out, 0, sizeof *out); }
