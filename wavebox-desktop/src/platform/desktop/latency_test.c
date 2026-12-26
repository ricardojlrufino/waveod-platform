/*
 * --latency-test: the round trip of the chosen devices as they are opened, for comparing --audio alsa and miniaudio. A
 * short burst of noise (-30 dBFS) is played RUNS times and searched for in the input, which must hear the output: a cable,
 * the monitor of a sound server's output, or a GP-150 (output 1, input 5: the pedal records its own mix).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "desktop.h"
#include "platform/audio.h"

#define RUNS    20
#define BURST   512
#define WINDOW  8192                    /* from a burst's first sample: up to 160 ms of delay */
#define SETTLE  500                     /* blocks before the first */

static float burst[BURST], heard[RUNS][WINDOW];
static volatile int run_now;
static int at, wait = SETTLE;

static void on_block(const int32_t *in, int32_t *out, int frames)
{
    memset(out, 0, sizeof *out * AUDIO_OUT_WORDS * (size_t)frames);
    if (wait > 0) {
        wait--;
        return;
    }
    for (int f = 0; f < frames && run_now < RUNS; f++, at++) {
        heard[run_now][at] = (float)in[AUDIO_IN_WORDS * f + 3] / 2147483648.0f;
        if (at < BURST)
            out[AUDIO_OUT_WORDS * f] = out[AUDIO_OUT_WORDS * f + 2] = (int32_t)(burst[at] * 0.0316f * 2147483520.0f);
    }
    if (at >= WINDOW && run_now < RUNS) {
        at = 0;
        wait = 7 + run_now;                     /* not always at the same place of the device's periods */
        run_now++;
    }
}

/* where the burst is in what was heard, in samples; -1 = nowhere */
static int find(const float *x)
{
    float best = 0, energy = 0, own = 0;
    int where = -1;
    for (int k = 0; k < BURST; k++)
        own += burst[k] * burst[k];
    for (int lag = 0; lag + BURST <= WINDOW; lag++) {
        float c = 0, e = 0;
        for (int k = 0; k < BURST; k++)
            c += burst[k] * x[lag + k], e += x[lag + k] * x[lag + k];
        if (fabsf(c) > best)
            best = fabsf(c), energy = e, where = lag;
    }
    return where >= 0 && best > 0.5f * sqrtf(own * energy) ? where : -1;
}

static int by_value(const void *a, const void *b) { return *(const float *)a < *(const float *)b ? -1 : 1; }

int desktop_latency_test(void)
{
    float ms[RUNS];
    int found = 0;
    uint32_t seed = 1;
    for (int i = 0; i < BURST; i++) {
        seed = seed * 1664525u + 1013904223u;
        burst[i] = (float)(int32_t)seed / 2147483648.0f;
    }
    if (audio_start(on_block))
        return 1;
    for (int waited = 0; run_now < RUNS && waited < 80; waited++)
        usleep(100000);
    const uint32_t late = audio_late_blocks();
    desktop_audio_end();
    if (run_now < RUNS) {
        printf("latency: the audio does not run (%s)\n", desktop_audio_error());
        return 1;
    }
    for (int i = 0; i < RUNS; i++) {
        const int lag = find(heard[i]);
        if (lag >= 0)
            ms[found++] = (float)lag * 1000.0f / (float)AUDIO_RATE;
    }
    if (!found) {
        printf("latency: the burst does not come back to the input\n");
        return 1;
    }
    qsort(ms, (size_t)found, sizeof *ms, by_value);
    printf("latency: %d of %d heard, min %.2f, median %.2f, max %.2f ms, %u late\n", found, RUNS, (double)ms[0],
           (double)ms[found / 2], (double)ms[found - 1], (unsigned)late);
    return 0;
}
