/*
 * The native C effect against the factory module, bit by bit, and its speed.
 *   armhf:    verify ID code.bin INIT PROCESS ref.bin   run the module (at its link address) and the C, save the
 *                                                     module's output
 *   aarch64:  verify ID ref.bin                       the C against the saved output
 *   both:     verify bench ID [code.bin INIT PROCESS] us per block of 64 (the module on armhf only)
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include "blocks/gp150/gp150.h"

#define CODE      0x61600u
#define BLOCKS    400
#define RUNS      40
#define N         (2 * GP150_FRAMES)

static const struct gp150_fx *fx;
static uintptr_t init_at, process_at;

static void pick(const char *id)
{
    for (int i = 0; i < GP150_PORTS; i++)
        if (gp150_ports[i]->id == (uint32_t)strtoul(id, 0, 16))
            fx = gp150_ports[i];
    if (!fx) {
        fprintf(stderr, "no port of %s\n", id);
        exit(2);
    }
}

static void flush_to_zero(void)         /* flush to zero and default NaN, as the pedal */
{
#if defined(__arm__)
    __asm__ volatile("vmsr fpscr, %0" : : "r"(0x03000000u));
#elif defined(__aarch64__)
    __asm__ volatile("msr fpcr, %0" : : "r"((unsigned long)0x03000000u));
#endif
}

/* a run: knobs, then blocks with the knobs changed along the way (the glides) and some bypassed */
static unsigned seed;
static unsigned rnd(unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 16) % n; }

struct step { float in[N], knobs[15]; int enabled; };

static void make_run(int r, struct step *s)
{
    float k[15] = { 40, 50, 50, 50, 50, 50, 50 };
    seed = 1000u + (unsigned)r;
    for (int b = 0; b < BLOCKS; b++) {
        if ((r && !b) || (r > 1 && b % 37 == 36))
            for (int i = 0; i < 7; i++)
                k[i] = (float)(rnd(5) == 0 ? (int)rnd(2) * 100 : (int)rnd(101));
        memcpy(s[b].knobs, k, sizeof k);
        s[b].enabled = r < 2 || (b % 101) < 90;
        for (int f = 0; f < N; f++)     /* noise, a ramp of level, silences */
            s[b].in[f] = (b % 50 > 45) ? 0.0f : ((float)rnd(20001) / 10000.0f - 1.0f) * (float)(b % 100) / 100.0f;
    }
}

static void run_native(const struct step *s, float *out)
{
    void *st = aligned_alloc(16, (fx->size + 15) & ~(size_t)15);
    fx->init(st, s[0].knobs);
    for (int b = 0; b < BLOCKS; b++) {
        float *io = out + b * N;
        memcpy(io, s[b].in, sizeof s[b].in);
        fx->process(st, io, GP150_FRAMES, s[b].knobs, s[b].enabled);
    }
    free(st);
}

#ifdef __arm__
static void load_module(const char *path)
{
    if (mmap((void *)0x60000, 0x10000, PROT_READ | PROT_WRITE | PROT_EXEC,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED)
        exit(2);
    FILE *f = fopen(path, "rb");
    if (!f || !fread((void *)CODE, 1, 0x8000, f))
        exit(2);
    fclose(f);
    __builtin___clear_cache((char *)0x60000, (char *)0x70000);
}

static void run_module(const struct step *s, float *out)
{
    typedef void (*init_fn)(const float *, const unsigned *);
    typedef void (*process_fn)(float *, unsigned short, const float *, float *, const unsigned char *,
                               const unsigned *, float **);
    unsigned beat[4] = { 500 };
    static float knobs[15], aux[N];
    memcpy(knobs, s[0].knobs, sizeof knobs);
    ((init_fn)init_at)(knobs, beat);
    for (int b = 0; b < BLOCKS; b++) {
        float *io = out + b * N;
        unsigned char enabled = (unsigned char)s[b].enabled;
        memcpy(io, s[b].in, sizeof s[b].in);
        memcpy(aux, s[b].in, sizeof aux);
        memcpy(knobs, s[b].knobs, sizeof knobs);
        ((process_fn)process_at)(io, GP150_FRAMES, knobs, aux, &enabled, beat, 0);
    }
}
#endif

static double ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e9 + (double)t.tv_nsec;
}

static void bench(const char *what, void (*run)(const struct step *, float *), const struct step *s, float *out)
{
    double best = 1e18;
    for (int i = 0; i < 30; i++) {
        double t = ns();
        run(s, out);
        t = ns() - t;
        best = t < best ? t : best;
    }
    printf("%-8s %.1f us per block of 64 (best of 30, 1333 available)\n", what, best / BLOCKS / 1000.0);
}

int main(int argc, char **argv)
{
    static struct step s[BLOCKS];
    static float got[BLOCKS * N], want[BLOCKS * N];
    flush_to_zero();
    if (argc >= 3 && !strcmp(argv[1], "bench")) {
        pick(argv[2]);
        make_run(0, s);
#ifdef __arm__
        if (argc > 5) {
            load_module(argv[3]);
            init_at = strtoul(argv[4], 0, 16), process_at = strtoul(argv[5], 0, 16);
            bench("module", run_module, s, got);
        }
#endif
        bench("C", run_native, s, got);
        return 0;
    }
#ifdef __arm__
    if (argc != 6)
        return 2;
    pick(argv[1]);
    load_module(argv[2]);
    init_at = strtoul(argv[3], 0, 16), process_at = strtoul(argv[4], 0, 16);
    FILE *f = fopen(argv[5], "wb");
#else
    if (argc != 3)
        return 2;
    pick(argv[1]);
    FILE *f = fopen(argv[2], "rb");
#endif
    if (!f)
        return 2;
    int bad = 0;
    for (int r = 0; r < RUNS; r++) {
        make_run(r, s);
#ifdef __arm__
        run_module(s, want);
        fwrite(want, sizeof want, 1, f);
#else
        if (fread(want, sizeof want, 1, f) != 1)
            return 2;
#endif
        run_native(s, got);
        if (memcmp(got, want, sizeof want)) {
            size_t i = 0;
            while (!memcmp(got + i, want + i, 4))
                i++;
            if (!bad++)
                printf("run %d differs first at block %zu sample %zu: C %.9g, module %.9g\n", r, i / N, i % N / 2,
                       got[i], want[i]);
        }
    }
    float peak = 0;
    for (int i = 0; i < BLOCKS * N; i++)
        peak = want[i] > peak ? want[i] : peak;
    printf("%-8s %d runs of %d blocks: %d differ (peak of the last %.3f)\n", fx->name, RUNS, BLOCKS, bad, peak);
    fclose(f);
    return bad != 0;
}
