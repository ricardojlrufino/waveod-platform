/* ogbench in.f32: every effect of libog over a mono signal in blocks of 64 at the audio's pace: time per block and
   what came out. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include "og.h"

#define SECONDS 8

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e6 + t.tv_nsec / 1e3; }

int main(int argc, char **argv)
{
    static float in[48000 * SECONDS];
    FILE *f = argc == 2 ? fopen(argv[1], "rb") : NULL;
    const long n = f ? (long)fread(in, 4, sizeof in / 4, f) / 64 * 64 : 0;
    if (!n) return 1;
    printf("menu;effect;params;mean_us;max_us;rms_dbfs;ok\n");
    for (int e = 0; e < og_count(); e++) {
        struct og_info info;
        og_info(e, &info);
        og_instance *h = og_new(e);
        double sum = 0, max = 0, power = 0;
        int finite = 1;
        for (long at = 0; at < n; at += 64) {
            float io[128];
            for (int i = 0; i < 64; i++) io[2 * i] = io[2 * i + 1] = in[at + i];
            const double t = now();
            og_process(h, io, 64, 1);
            const double d = now() - t;
            sum += d;
            if (d > max) max = d;
            for (int i = 0; i < 128; i++) {
                if (!isfinite(io[i])) finite = 0;
                else power += (double)io[i] * io[i];
            }
            usleep(500);
        }
        og_free(h);
        printf("%s;%s;%d;%.1f;%.1f;%.1f;%s\n", info.menu, info.name, info.nparams, sum / (n / 64), max,
               10 * log10(power / (2 * n) + 1e-20), finite ? "yes" : "NOT FINITE");
        fflush(stdout);
    }
    return 0;
}
