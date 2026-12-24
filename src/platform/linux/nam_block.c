/*
 * NAM captures as models of the AMP menu. Each .nam gets a library entry made here, so the loader, the presets and the
 * editor protocol treat it as an installed effect: the panel lists it under AMP with no change there. The small
 * model of the file (A2 Lite) runs here: it fits the block with the factory effects, the full one does not
 * (docs/wavebox). Gain into the network and Volume out of it, -20..+20 dB at 0..100; the output is normalised to
 * -18 dB of loudness, as the NAM plugin does. With waveod-nam beside this program there is a third one, the switch
 * Full: that process runs the full model (nam_shared.h), and the small one stands in while it has no result.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "fw/bytes.h"
#include "fw/crc32.h"
#include "linux.h"
#include "nam.h"
#include "nam_shared.h"
#include "ui/gp150/gp_model.h"

#define MODELS  32
#define ENTRY   256
#define META    0x34
#define PARAMS  (META + 0x18)
#define TEXT    (PARAMS + 3 * 24)
#define COST    22                      /* of the chain's 100: as the factory's dearest amps; measured 270 us */
#define FRAMES  NAM_SHARED_FRAMES
#define FULL_CPU "2"                    /* the audio is on 3 */
#define SHARED  "/dev/shm/waveod-nam"

static struct { uint8_t entry[ENTRY]; char path[512]; } models[MODELS];
static int count;
static struct { void *net, *big; float out; int of; } running[GP_BLOCKS];   /* big: A2 Full (wavebox) */
static struct nam_shared *shared;       /* 0 = no waveod-nam */
static int full_block = -1;             /* one core for it: one block at a time plays Full, the others Lite */
static uint32_t full_blocks, full_missed, full_waited, full_wait_max;
/* The card hands the blocks over unevenly, so a result may not be there yet: how long to wait for it. The block has
   1333 us and, with Full, little else runs in it; the output queue holds 3 blocks. */
#define FULL_WAIT_US 600
static uint32_t full_last;              /* the block it was given before, 0 = none to take */

/* waveod-nam, when it is beside this program */
static void full_start(void)
{
    char path[512];
    ssize_t n = readlink("/proc/self/exe", path, sizeof path - 16);
    if (n <= 0)
        return;
    path[n] = 0;
    char *slash = strrchr(path, '/');
    if (!slash)
        return;
    strcpy(slash + 1, "waveod-nam");
    if (access(path, X_OK))
        return;
    int fd = open(SHARED, O_RDWR | O_CREAT | O_TRUNC, 0600);
    void *map = MAP_FAILED;
    if (fd >= 0 && !ftruncate(fd, sizeof *shared))
        map = mmap(0, sizeof *shared, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (fd >= 0)
        close(fd);
    if (map == MAP_FAILED) {
        perror(SHARED);
        return;
    }
    pid_t pid = fork();
    if (!pid) {
        execl(path, path, SHARED, FULL_CPU, (char *)0);
        perror(path);
        _exit(1);
    }
    if (pid > 0)
        shared = map;
}

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, v);
    put16(p + 2, v >> 16);
}

static void put_float(uint8_t *p, float f)
{
    uint32_t v;
    memcpy(&v, &f, 4);
    put32(p, v);
}

static uint32_t text(uint8_t *e, uint32_t *at, const char *s, int max)
{
    uint32_t start = *at;
    for (int i = 0; i < max && s[i]; i++)
        e[(*at)++] = (uint8_t)s[i];
    e[(*at)++] = 0;
    return start;
}

static void make_entry(uint8_t *e, const char *name)
{
    memset(e, 0, ENTRY);
    put32(e + 4, ENTRY);
    put32(e + 0x24, 0xffaa55aau);
    /* the id is kept in the presets: it goes by the file's name */
    put32(e + META, 0x07fe0000u | (crc32(0, (const uint8_t *)name, (uint32_t)strlen(name)) & 0xffffu));
    uint32_t at = TEXT;
    put32(e + META + 4, text(e, &at, name, 16));
    put32(e + META + 8, text(e, &at, "NAM", 8));
    put32(e + META + 0x0c, 0xffffffffu);        /* no default cabinet */
    put16(e + META + 0x10, COST);
#ifdef WAVEOD_A64
    int params = 3;                             /* Full runs in this process */
#else
    int params = shared ? 3 : 2;
#endif
    put16(e + META + 0x12, (uint32_t)params);
    put32(e + META + 0x14, PARAMS);
    static const char *const names[3] = { "Gain", "Volume", "Full" };
    for (int k = 0; k < params; k++) {
        uint8_t *p = e + PARAMS + 24 * k;
        put32(p, text(e, &at, names[k], 8));
        put_float(p + 4, 0.0f);
        put_float(p + 8, k < 2 ? 100.0f : 1.0f);      /* 0..1 by 1: the panel shows a switch */
        put_float(p + 12, 1.0f);
        put_float(p + 16, k < 2 ? 50.0f : 0.0f);
        p[20] = (uint8_t)k;
    }
}

#ifdef WAVEOD_A64
/* A2 Full does not fit the block beside anything else: each Full amp runs on a core of its own and gives its result
   one block later. PIPES of them; one more, and a second one in the same lane (a64_fx.c), plays Lite: run in the chain
   it stops the card. */
#define PIPES        2
#define PIPE_RT      79
#define PIPE_WAIT_US 1200            /* from asking for a result to giving it up */
static const int pipe_cpu[PIPES] = { 1, 0 };            /* the audio is on 3, the other lane on 2 */
static struct pipe {
    int owner;                      /* block + 1, 0 = free */
    uint32_t sent, done;            /* jobs given and finished */
    void *net;
    float in[2][FRAMES], out[2][FRAMES];
    int primed;                     /* job `sent` is the block before of this owner */
    int ready;
} pipes[PIPES];
static uint8_t lite_only[GP_BLOCKS];
static uint32_t pipe_blocks, pipe_missed;

static void *pipe_loop(void *arg)
{
    struct pipe *p = arg;
    uint32_t seen = 0;
#ifdef __aarch64__
    __builtin_aarch64_set_fpcr(__builtin_aarch64_get_fpcr() | 1u << 24);       /* flush to zero */
#endif
    for (;;) {
        uint32_t sent = __atomic_load_n(&p->sent, __ATOMIC_ACQUIRE);
        if (sent == seen) {
            syscall(SYS_futex, &p->sent, FUTEX_WAIT_PRIVATE, seen, 0, 0, 0);
            continue;
        }
        seen = sent;
        nam_run(p->net, p->in[sent & 1], p->out[sent & 1], FRAMES);
        __atomic_store_n(&p->done, sent, __ATOMIC_RELEASE);
    }
    return 0;
}

static void pipes_start(void)
{
    for (int i = 0; i < PIPES; i++) {
        pthread_t t;
        pthread_attr_t a;
        struct sched_param prio = { .sched_priority = PIPE_RT };
        cpu_set_t cpu;
        pthread_attr_init(&a);
        CPU_ZERO(&cpu);
        CPU_SET(pipe_cpu[i], &cpu);
        pthread_attr_setaffinity_np(&a, sizeof cpu, &cpu);
        pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
        pthread_attr_setschedpolicy(&a, SCHED_FIFO);
        pthread_attr_setschedparam(&a, &prio);
        pipes[i].ready = !pthread_create(&t, &a, pipe_loop, &pipes[i]);
        pthread_attr_destroy(&a);
        if (!pipes[i].ready)
            fprintf(stderr, "nam: no real-time thread on CPU %d, its Full amp stays in the chain\n", pipe_cpu[i]);
    }
}

static uint32_t pipe_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000000u + t.tv_nsec / 1000u);
}

/* whether job `job` is done, waiting for it a while */
static int pipe_wait(struct pipe *p, uint32_t job)
{
    for (const uint32_t t = pipe_now(); __atomic_load_n(&p->done, __ATOMIC_ACQUIRE) != job;) {
        if (pipe_now() - t > PIPE_WAIT_US)
            return 0;
#ifdef __aarch64__
        __asm__ volatile("yield");
#endif
    }
    return 1;
}

static struct pipe *pipe_of(int b)
{
    for (int i = 0; i < PIPES; i++)
        if (__atomic_load_n(&pipes[i].owner, __ATOMIC_ACQUIRE) == b + 1)
            return &pipes[i];
    return 0;
}

static void pipe_free(int b)
{
    struct pipe *p = pipe_of(b);
    if (p) {
        p->primed = 0;
        __atomic_store_n(&p->owner, 0, __ATOMIC_RELEASE);
    }
}

int nam_delay(int b) { return pipe_of(b) != 0; }

void nam_keep_lite(int b, int on) { lite_only[b] = (uint8_t)on; }

/* hands `in` to the block's core and takes the block before into mono (silence when there is none). 0 = no core */
static int pipe_process(int b, void *net, const float *in, float *mono)
{
    struct pipe *p = pipe_of(b);
    for (int i = 0; !p && i < PIPES; i++)       /* two lanes may ask at once */
        if (pipes[i].ready && __sync_bool_compare_and_swap(&pipes[i].owner, 0, b + 1))
            p = &pipes[i];
    if (!p)
        return 0;
    memset(mono, 0, FRAMES * sizeof *mono);
    pipe_blocks++;
    if (!pipe_wait(p, p->sent)) {               /* still on an old job: this block is lost */
        pipe_missed++;
        p->primed = 0;
        return 1;
    }
    if (p->primed)
        memcpy(mono, p->out[p->sent & 1], sizeof p->out[0]);
    const uint32_t job = p->sent + 1;
    p->net = net;
    memcpy(p->in[job & 1], in, sizeof p->in[0]);
    p->primed = 1;
    __atomic_store_n(&p->sent, job, __ATOMIC_RELEASE);
    syscall(SYS_futex, &p->sent, FUTEX_WAKE_PRIVATE, 1, 0, 0, 0);
    return 1;
}
#endif

static int by_name(const void *a, const void *b) { return strcmp(a, b); }

void nam_scan(const char *dir)
{
    static char found[MODELS][256];
    int n = 0;
    DIR *d = opendir(dir);
    if (!d) {
        perror(dir);
        return;
    }
    for (struct dirent *f; n < MODELS && (f = readdir(d));) {
        size_t len = strlen(f->d_name);
        if (len > 4 && len < sizeof found[0] && !strcmp(f->d_name + len - 4, ".nam"))
            strcpy(found[n++], f->d_name);
    }
    closedir(d);
#if defined(WAVEOD_DESKTOP)          /* Full runs in the chain: a PC has the time, and its cores are not ours to pin */
    (void)n;
#elif defined(WAVEOD_A64)
    if (n)
        pipes_start();
#else
    if (n)
        full_start();
#endif
    qsort(found, (size_t)n, sizeof found[0], by_name);
    for (int i = 0; i < n; i++) {
        snprintf(models[count].path, sizeof models[0].path, "%s/%s", dir, found[i]);
        found[i][strlen(found[i]) - 4] = 0;
        make_entry(models[count].entry, found[i]);
        printf("NAM: %s (id %08x)\n", found[i], (unsigned)rd32(models[count].entry + META));
        count++;
    }
}

const uint8_t *nam_entry(int i) { return i >= 0 && i < count ? models[i].entry : 0; }

static int index_of(const uint8_t *entry)
{
    for (int i = 0; i < count; i++)
        if (entry == models[i].entry)
            return i;
    return -1;
}

int nam_is(const uint8_t *entry) { return index_of(entry) >= 0; }

/* the audio leaves the block alone while these run (fx.c: process_at 0), and shares its CPU with this thread */
void nam_unload(int b)
{
    if (full_block == b) {
        full_block = -1;
        full_last = 0;
    }
#ifdef WAVEOD_A64
    for (int i = 0; i < PIPES; i++)         /* a core may still have the network, its pipe given up or not */
        if (running[b].big && pipes[i].net == running[b].big)
            while (!pipe_wait(&pipes[i], pipes[i].sent))
                ;
    pipe_free(b);
#endif
    if (running[b].net)
        nam_close(running[b].net);
    running[b].net = 0;
    if (running[b].big)
        nam_close(running[b].big);
    running[b].big = 0;
}

int nam_load(int b, const uint8_t *entry)
{
    int i = index_of(entry);
    nam_unload(b);
    if (i < 0 || !(running[b].net = nam_open(models[i].path, 0.0, FRAMES, 48000.0)))
        return 0;
#ifdef WAVEOD_A64                /* both sizes, so that the Full switch changes without loading */
    running[b].big = nam_open(models[i].path, 1.0, FRAMES, 48000.0);
#endif
    double loudness = nam_loudness(running[b].net);
    running[b].of = i;
    running[b].out = loudness < 1e8 ? powf(10.0f, (float)(-18.0 - loudness) / 20.0f) : 1.0f;
    return 1;
}

static float gain_of(float knob) { return powf(10.0f, (knob - 50.0f) * 0.4f / 20.0f); }

static uint32_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)t.tv_sec * 1000000u + (uint32_t)(t.tv_nsec / 1000);
}

/* 1 once waveod-nam has done that block */
static int full_wait(uint32_t block)
{
    uint32_t start = 0, waited = 0;
    for (;;) {
        uint32_t done = __atomic_load_n(&shared->done, __ATOMIC_ACQUIRE);
        if (done == block)
            break;
        if (!start)
            start = now_us();
        else if ((waited = now_us() - start) >= FULL_WAIT_US)
            return 0;
        struct timespec left = { 0, (long)(FULL_WAIT_US - waited) * 1000 };
        syscall(SYS_futex, &shared->done, FUTEX_WAIT, done, &left, 0, 0);
    }
    if (start) {
        waited = now_us() - start;
        full_waited++;
        if (waited > full_wait_max)
            full_wait_max = waited;
    }
    return 1;
}

/* Hands the block to waveod-nam and takes the result of the block before into mono. 0 = it has none: not loaded
   yet, just switched on, or late. */
static int full_process(int b, const float *in, float *mono)
{
    const char *path = models[running[b].of].path;
    if (strcmp(shared->path, path)) {
        memcpy(shared->path, path, sizeof shared->path);
        __atomic_add_fetch(&shared->want, 1, __ATOMIC_RELEASE);
    }
    int loaded = __atomic_load_n(&shared->ready, __ATOMIC_ACQUIRE) == shared->want;
    int got = full_last && loaded && full_wait(full_last);
    if (got)
        memcpy(mono, shared->out[full_last & 1], sizeof shared->out[0]);
    if (loaded) {
        full_blocks++;
        full_missed += full_last && !got;
    }
    uint32_t next = shared->sent + 1;
    memcpy(shared->in[next & 1], in, sizeof shared->in[0]);
    __atomic_store_n(&shared->sent, next, __ATOMIC_RELEASE);
    syscall(SYS_futex, &shared->sent, FUTEX_WAKE, 1, 0, 0, 0);
    full_last = loaded ? next : 0;
    return got;
}

void nam_report(void)
{
#ifdef WAVEOD_A64
    static uint32_t piped;
    if (pipe_blocks != piped) {
        piped = pipe_blocks;
        printf("nam full: %u blocks on their own cores, %u late (silent)\n", (unsigned)pipe_blocks, (unsigned)pipe_missed);
    }
#endif
    static uint32_t told;
    if (full_blocks != told) {
        told = full_blocks;
        printf("nam full: %u blocks, %u late (played lite), %u waited for, at most %u us\n", (unsigned)full_blocks,
               (unsigned)full_missed, (unsigned)full_waited, (unsigned)full_wait_max);
    }
}

#ifdef WAVEOD_A64
/* an amp: mono in (left), the same out on both. Each block has its own networks, so two lanes may run two at once
   on two cores (a64_fx.c) */
void nam_process(int b, float *io, const float *knobs, int enabled)
{
    const int full = enabled && !lite_only[b] && knobs[2] >= 0.5f && running[b].big;
    if (!full)
        pipe_free(b);
    if (!enabled || !running[b].net)
        return;
    float mono[FRAMES], in[FRAMES], gain = gain_of(knobs[0]), out = gain_of(knobs[1]) * running[b].out;
    for (int f = 0; f < FRAMES; f++)
        in[f] = io[2 * f] * gain;
#ifdef WAVEOD_DESKTOP                /* no core of its own for Full: the big model runs here, with no block of delay */
    nam_run(full ? running[b].big : running[b].net, in, mono, FRAMES);
#else
    if (!(full && pipe_process(b, running[b].big, in, mono)))
        nam_run(running[b].net, in, mono, FRAMES);
#endif
    for (int f = 0; f < FRAMES; f++) {
        float v = mono[f] * out;
        io[2 * f] = io[2 * f + 1] = isfinite(v) ? v : 0.0f;
    }
}
#else
/* an amp: mono in (left), the same out on both */
void nam_process(int b, float *io, const float *knobs, int enabled)
{
    int full = shared && enabled && running[b].net && knobs[2] >= 0.5f;
    if (!full && full_block == b) {
        full_block = -1;
        full_last = 0;
    }
    if (!enabled || !running[b].net)
        return;
    if (full && full_block < 0)
        full_block = b;
    float mono[FRAMES], in[FRAMES], gain = gain_of(knobs[0]), out = gain_of(knobs[1]) * running[b].out;
    for (int f = 0; f < FRAMES; f++)
        in[f] = io[2 * f] * gain;
    if (!(full && full_block == b && full_process(b, in, mono)))
        nam_run(running[b].net, in, mono, FRAMES);
    for (int f = 0; f < FRAMES; f++) {
        float v = mono[f] * out;
        io[2 * f] = io[2 * f + 1] = isfinite(v) ? v : 0.0f;
    }
}
#endif
