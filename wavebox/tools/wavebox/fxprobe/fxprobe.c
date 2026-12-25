/*
 * The waveOD effect loader (engine/gp150/fx.c, itself) as an armhf Linux process: the pedal's memory mapped at its own
 * addresses, each model in the factory window and moved away from it, against make_ref.py's output.
 *
 *   fxprobe DIR                    compare every record of DIR/ref.bin, bit by bit
 *   fxprobe DIR chain MENU:ID ...  time a chain of up to 12 blocks at the models' defaults
 *   fxprobe DIR route MENU:ID MENU:ID  the chain modes with these two, against each run alone
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "engine/gp150/fx.c"
#include "model/route.h"

void gp_fx_mute(int on) { (void)on; }
void audio_set_mono(int on) { (void)on; }
void audio_sync(void) {}
const uint8_t *nam_entry(int i) { (void)i; return 0; }
int nam_is(const uint8_t *e) { (void)e; return 0; }
int nam_load(int b, const uint8_t *e) { (void)b; (void)e; return 0; }
void nam_unload(int b) { (void)b; }
void nam_process(int b, float *io, const float *k, int on) { (void)b; (void)io; (void)k; (void)on; }
void ir_describe(const uint8_t *cab) { (void)cab; }
int ir_count(void) { return 0; }
const uint8_t *ir_entry(int i) { (void)i; return 0; }
const char *ir_name(int i) { (void)i; return ""; }
int ir_slot(int i) { (void)i; return 0; }
uint32_t ir_word(int i) { (void)i; return 0; }
void safety_feed(void) {}
const uint8_t *flash_ptr(uint32_t offset, uint32_t len) { (void)offset; (void)len; return 0; }    /* no VFX slots */
int flash_erase_sector(uint32_t offset) { (void)offset; return -1; }
int flash_program(uint32_t o, const void *d, uint32_t n) { (void)o; (void)d; (void)n; return -1; }

static const struct { uint32_t at, size; } regions[] = {
    { 0x00020000u, 0x00060000u },       /* effect code */
    { 0x20200000u, 0x00060000u },       /* OCRAM windows */
    { 0x60800000u, 0x00280000u },       /* library, cabinets */
    { 0x80500000u, 0x01a00000u },       /* SDRAM windows */
    { 0xe000e000u, 0x00001000u },       /* SCS: FPDSCR, SysTick */
};

static void die(const char *what) { perror(what); exit(2); }

static void load_file(const char *dir, const char *name, uint32_t at)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        die(path);
    for (ssize_t n; (n = read(fd, (void *)(uintptr_t)at, 0x10000)) > 0;)
        at += (uint32_t)n;
    close(fd);
}

static void pedal_memory(const char *dir)
{
    for (unsigned i = 0; i < sizeof regions / sizeof regions[0]; i++) {
        void *want = (void *)(uintptr_t)regions[i].at;
        if (mmap(want, regions[i].size, PROT_READ | PROT_WRITE | PROT_EXEC,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) != want) {
            fprintf(stderr, "region 0x%08x: ", regions[i].at);
            die("mmap");
        }
    }
    load_file(dir, "library.bin", LIBRARY);
    load_file(dir, "cabs.bin", CABS);
    fx_setup(0);
}

static int model_of(int b, uint32_t id)
{
    for (int i = 0; i < gp_fx_models(b); i++)
        if (gp_fx_model_id(b, i) == id)
            return i;
    return -1;
}

static int run_block(int b, const float *signal_, int blocks, float *out)
{
    uint8_t order_ = (uint8_t)b;
    gp_fx_order(&order_, 1, &(struct chain_prog){ 0 });
    for (int n = 0; n < blocks; n++) {
        float io[2 * FX_FRAMES], aux[2 * FX_FRAMES];
        for (int f = 0; f < FX_FRAMES; f++)
            io[2 * f] = io[2 * f + 1] = aux[2 * f] = aux[2 * f + 1] = signal_[n * FX_FRAMES + f];
        fx_process(io, aux);
        memcpy(out + 2 * FX_FRAMES * n, io, sizeof io);
    }
    return 0;
}

static int compare(const char *dir)
{
    char path[512];
    snprintf(path, sizeof path, "%s/ref.bin", dir);
    FILE *f = fopen(path, "rb");
    uint32_t head[3];
    if (!f || fread(head, 4, 3, f) != 3 || memcmp(head, "FXR1", 4))
        die(path);
    int count = (int)head[1], blocks = (int)head[2];
    size_t in_size = 4u * FX_FRAMES * (size_t)blocks, out_size = 2 * in_size;
    float *signal_ = malloc(in_size), *want = malloc(out_size), *got = malloc(out_size);
    if (fread(signal_, 1, in_size, f) != in_size)
        die("ref");
    int bad[2] = { 0, 0 }, missing = 0;
    for (int r = 0; r < count; r++) {
        uint32_t key[2];
        float values[15];
        if (fread(key, 4, 2, f) != 2 || fread(values, 4, 15, f) != 15 || fread(want, 1, out_size, f) != out_size)
            die("ref");
        int menu = (int)key[0];
        /* block 0 takes the factory window, block 1 of the same menu is moved */
        for (int b = 0; b < 2; b++) {
            gp_fx_assign(0, -1);
            gp_fx_assign(1, -1);
            if (gp_fx_assign(0, menu) || (b && gp_fx_assign(1, menu))) {
                missing++;
                printf("menu %d id %08x block %d: no memory\n", menu, key[1], b);
                continue;
            }
            int m = model_of(b, key[1]);
            if (m < 0) {
                missing++;
                printf("menu %d id %08x: not listed\n", menu, key[1]);
                continue;
            }
            gp_fx_load(b, m);
            gp_fx_enable(b, 1);
            gp_fx_set_knobs(b, values);
            if (!process_at[b]) {
                missing++;
                printf("menu %d %s block %d: not loaded\n", menu, gp_fx_model_name(b, m), b);
                continue;
            }
            run_block(b, signal_, blocks, got);
            if (memcmp(got, want, out_size)) {
                size_t i = 0;
                while (!memcmp(got + i, want + i, 4))
                    i++;
                bad[b]++;
                printf("menu %d %s %s: differs from block %zu (%g, emulator %g)\n", menu, gp_fx_model_name(b, m),
                       b ? "moved" : "home", i / (2 * FX_FRAMES), got[i], want[i]);
            }
        }
        fflush(stdout);
    }
    printf("%d records: %d differ in the factory window, %d moved, %d not run\n", count, bad[0], bad[1], missing);
    return bad[0] || bad[1] || missing;
}

static int by_value(const void *a, const void *b) { return *(const uint32_t *)a > *(const uint32_t *)b ? 1 : -1; }

static int chain(int n, char **spec)
{
    uint8_t order_[GP_BLOCKS];
    for (int b = 0; b < n; b++) {
        int menu = atoi(spec[b]);
        const char *colon = strchr(spec[b], ':');
        if (!colon || gp_fx_assign(b, menu)) {
            fprintf(stderr, "block %s: cannot be placed\n", spec[b]);
            return 2;
        }
        int m = model_of(b, (uint32_t)strtoul(colon + 1, 0, 16));
        if (m < 0)
            return 2;
        gp_fx_load(b, m);
        gp_fx_enable(b, 1);
        printf("block %d: menu %d %s\n", b, menu, gp_fx_model_name(b, m));
        order_[b] = (uint8_t)b;
    }
    gp_fx_order(order_, n, &(struct chain_prog){ 0 });
    mlockall(MCL_CURRENT | MCL_FUTURE);
    struct sched_param prio = { .sched_priority = 80 };
    if (sched_setscheduler(0, SCHED_FIFO, &prio))
        perror("SCHED_FIFO (move this shell to the root cgroup)");
    enum { BLOCKS_TIMED = 15000 };              /* 20 s of audio */
    static uint32_t took[BLOCKS_TIMED];
    uint64_t sum = 0;
    int late = 0;
    uint32_t hash = 2166136261u;                /* of the audio out: two runs of a chain compare by it */
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    /* one block each 64 / 48000 s, as the audio asks for them: a FIFO thread that never waits is throttled by the
       kernel (50 ms a second), and the caches cool between blocks as they will when playing */
    for (int k = 0; k < BLOCKS_TIMED; k++) {
        float io[2 * FX_FRAMES], aux[2 * FX_FRAMES];
        for (int f = 0; f < 2 * FX_FRAMES; f++)
            io[f] = aux[f] = (k / 750) & 1 ? 0.0f : 0.3f * (float)((f * 37 + k * 11) % 200 - 100) / 100.0f;
        uint32_t t = cycles();
        fx_process(io, aux);
        took[k] = (cycles() - t) / 600u;        /* us */
        sum += took[k];
        for (const uint8_t *q = (const uint8_t *)io; q < (const uint8_t *)(io + 2 * FX_FRAMES); q++)
            hash = (hash ^ *q) * 16777619u;
        late += took[k] > 1333;
        next.tv_nsec += 1333333;
        if (next.tv_nsec >= 1000000000)
            next.tv_nsec -= 1000000000, next.tv_sec++;
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, 0);
    }
    qsort(took, BLOCKS_TIMED, 4, by_value);
    printf("us per block of 64 (1333): mean %u, median %u, p99.9 %u, worst %u, %d over the block\n", (unsigned)(sum / BLOCKS_TIMED),
           took[BLOCKS_TIMED / 2], took[BLOCKS_TIMED - 15], took[BLOCKS_TIMED - 1], late);
    printf("audio hash %08x\n", (unsigned)hash);
    return 0;
}

/* the chain modes against the same two blocks run one at a time: block 0 in lane A, block 1 in lane B */
enum { ROUTE_TEST = 400 };
static float x[ROUTE_TEST * FX_FRAMES], alone[2][2 * FX_FRAMES * ROUTE_TEST], mixed[2 * FX_FRAMES * ROUTE_TEST];

static int menus[2], picks[2];

static void reload(int b) { gp_fx_load(b, picks[b]); gp_fx_enable(b, 1); }     /* the module's state cleared */

static void run_path(const uint8_t *blocks, int n, const struct chain_prog *prog, const float *in, float *out)
{
    gp_fx_order(blocks, n, prog);
    for (int k = 0; k < ROUTE_TEST; k++) {
        float io[2 * FX_FRAMES], aux[2 * FX_FRAMES];
        for (int f = 0; f < FX_FRAMES; f++)
            io[2 * f] = io[2 * f + 1] = aux[2 * f] = aux[2 * f + 1] = in[k * FX_FRAMES + f];
        fx_process(io, aux);
        memcpy(out + 2 * FX_FRAMES * k, io, sizeof io);
    }
}

static int same_as(const char *what, const float *got, float (*want)(int))
{
    float worst = 0.0f, level = 0.0f;
    for (int i = 0; i < 2 * FX_FRAMES * ROUTE_TEST; i++) {
        float d = got[i] - want(i), a = got[i] < 0 ? -got[i] : got[i];
        worst = d > worst ? d : -d > worst ? -d : worst;
        level = a > level ? a : level;
    }
    int ok = worst <= 1e-6f && level > 1e-3f;
    printf("%-26s peak %.4f, largest difference %g: %s\n", what, level, worst, ok ? "ok" : "FAIL");
    return !ok;
}

static float want_parallel(int i) { return alone[0][i] * 0.5f + alone[1][i] * 0.5f; }
static float want_dual(int i) { return alone[i & 1][i]; }
static float want_dry_left(int i) { return i & 1 ? alone[1][i] : x[i / 2]; }
static float want_series(int i) { return mixed[i]; }

static int routes(char **spec)
{
    static struct preset p;
    struct chain_prog prog, none = { 0 };
    static float got[2 * FX_FRAMES * ROUTE_TEST];
    uint8_t both[2] = { 0, 1 };
    for (int b = 0; b < 2; b++) {
        const char *colon = strchr(spec[b], ':');
        menus[b] = atoi(spec[b]);
        if (!colon || gp_fx_assign(b, menus[b]) || (picks[b] = model_of(b, (uint32_t)strtoul(colon + 1, 0, 16))) < 0)
            return fprintf(stderr, "block %s: cannot be placed\n", spec[b]), 2;
        printf("block %d: %s\n", b, gp_fx_model_name(b, picks[b]));
    }
    for (int i = 0; i < ROUTE_TEST * FX_FRAMES; i++)
        x[i] = 0.3f * (float)((i * 37 + i / 64 * 11) % 200 - 100) / 100.0f;
    for (int b = 0; b < 2; b++) {
        reload(b);
        uint8_t one = (uint8_t)b;
        run_path(&one, 1, &none, x, alone[b]);
    }
    memset(&p, 0, sizeof p);
    preset_route_default(&p, &p.route);
    p.order[0] = 0, p.order[1] = 1, p.count = 2;
    p.route.cell[0] = 0, p.route.cell[1] = ROUTE_COLS;
    p.route.split = 0, p.route.merge = ROUTE_COLS;
    int bad = 0;

    reload(0), reload(1);
    run_path(both, 2, &none, x, mixed);
    p.route.mode = ROUTE_SERIAL;
    p.route.cell[1] = 1;
    route_program(&p, &prog);
    reload(0), reload(1);
    run_path(both, 2, &prog, x, got);
    bad |= same_as("series", got, want_series);
    p.route.cell[1] = ROUTE_COLS;

    p.route.mode = ROUTE_PARALLEL;
    route_program(&p, &prog);
    reload(0), reload(1);
    run_path(both, 2, &prog, x, got);
    bad |= same_as("parallel", got, want_parallel);

    p.route.mode = ROUTE_DUAL;
    route_program(&p, &prog);
    reload(0), reload(1);
    run_path(both, 2, &prog, x, got);
    bad |= same_as("dual L/R", got, want_dual);

    if (menus[0] == MENU_CAB) {
        no_cab = 1;
        reload(0), reload(1);
        run_path(both, 2, &prog, x, got);
        bad |= same_as("dual, L without cabinet", got, want_dry_left);
    }
    return bad;
}

int main(int argc, char **argv)
{
    if (argc == 5 && !strcmp(argv[2], "route")) {
        pedal_memory(argv[1]);
        return routes(argv + 3);
    }
    if (argc < 2 || (argc > 2 && (strcmp(argv[2], "chain") || argc < 4 || argc > 3 + GP_BLOCKS))) {
        fprintf(stderr, "fxprobe DIR [chain MENU:ID ...]\n");
        return 2;
    }
    pedal_memory(argv[1]);
    return argc == 2 ? compare(argv[1]) : chain(argc - 3, argv + 3);
}
