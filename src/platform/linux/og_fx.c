/*
 * The effects of a native build of the box: OpenGP150's (tools/tvbox/opengp150, GPL-3.0-only) behind the interface of
 * ui/gp150/gp_model.h, in place of board/gp150/fx.c and the factory's modules. Its 11 categories are the app's menus
 * in order. Each block is an instance of its own; the panel is told of the effects by records in the factory
 * library's format, made here. The NAM captures (nam_block.c) are amps after OpenGP150's.
 *
 * GP_KNOBS is 15 and the screen's list 12: an effect with more parameters keeps the rest at their defaults.
 */
#define _GNU_SOURCE
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "board/gp150/board.h"
#include "board/gp150/vfx.h"
#include "engine/chain.h"
#include "linux.h"
#include "og.h"
#include "cost.h"
#include "ui/gp150/gp_app.h"

#define EFFECTS     ((int)(sizeof og_cost))
#define META        0x34u
#define BLOCK_US    (1000000u * FX_FRAMES / 48000u)

/* a library entry: what vfx_about and the panel read of one. Those of nam_block.c are of the same layout */
struct meta { uint32_t id, name, type, link; uint16_t cost, nparams; uint32_t params; };
struct rparam { uint32_t name; float min, max, step, def; uint8_t knob, unused, sync, unit; };
struct record {
    uint8_t head[META];
    struct meta meta;
    char name[32], type[12];
    struct rparam param[GP_KNOBS];
    char param_name[GP_KNOBS][24];
};

static struct record records[64];
static int first_of[GP_MENUS], nof[GP_MENUS], nnam;
static og_instance *inst[GP_BLOCKS];
static int8_t menu_of[GP_BLOCKS];
static uint8_t model[GP_BLOCKS], enabled[GP_BLOCKS];
static uint8_t captured[GP_BLOCKS];             /* the block runs a NAM capture */
static float knobs[GP_BLOCKS][GP_KNOBS];
static int bpm = 120;
static struct path {
    uint8_t n, order[GP_BLOCKS];
    struct chain_prog prog;
} paths[2];
static volatile uint8_t path_cur, no_cab;
static volatile uint32_t peak;

static void make_records(void)
{
    static const char *const menus[GP_MENUS] = { "PRE", "WAH", "DRIVE", "", "AMP", "GATE", "CAB", "EQ", "MOD",
                                                 "DELAY", "REVERB", "VOL" };
    static const uint8_t units[] = { 0, 30, 39, 25, 34 };      /* vfx.c's display codes of og_param.unit */
    if (og_count() != EFFECTS || EFFECTS > 64) {
        fprintf(stderr, "og: %d effects, %d costs (cost.h is of another library)\n", og_count(), EFFECTS);
        exit(1);
    }
    for (int i = 0; i < EFFECTS; i++) {
        struct record *r = &records[i];
        struct og_info info;
        int menu = 0;
        og_info(i, &info);
        while (menu < GP_MENUS - 1 && strcmp(menus[menu], info.menu))
            menu++;
        if (!nof[menu]++)
            first_of[menu] = i;
        const int n = info.nparams < GP_KNOBS ? info.nparams : GP_KNOBS;
        r->meta.id = info.id;
        r->meta.name = offsetof(struct record, name);
        r->meta.type = r->meta.link = offsetof(struct record, type);
        r->meta.cost = og_cost[i];
        r->meta.nparams = (uint16_t)n;
        r->meta.params = offsetof(struct record, param);
        snprintf(r->name, sizeof r->name, "%s", info.name);
        snprintf(r->type, sizeof r->type, "%s", "OpenGP150");
        for (int k = 0; k < n; k++) {
            struct og_param p;
            og_param(i, k, &p);
            memcpy(r->param_name[k], p.name, sizeof p.name);
            r->param[k].name = (uint32_t)(offsetof(struct record, param_name) + 24u * (unsigned)k);
            r->param[k].min = p.min;
            r->param[k].max = p.max;
            r->param[k].step = p.step > 0.0f ? p.step : 1.0f;
            r->param[k].def = p.def;
            r->param[k].knob = (uint8_t)k;
            r->param[k].unit = units[p.unit];
        }
    }
}

/* model i of a menu: OpenGP150's and, among the amps, the captures after them */
static const uint8_t *entry_at(int menu, int i)
{
    if (i < nof[menu])
        return (const uint8_t *)&records[first_of[menu] + i];
    return menu == NAM_MENU ? nam_entry(i - nof[menu]) : 0;
}

static int models_of(int menu) { return nof[menu] + (menu == NAM_MENU ? nnam : 0); }
static const uint8_t *entry_of(int b) { return entry_at(menu_of[b], model[b]); }

static struct meta meta_of(const uint8_t *e)
{
    struct meta m;
    memcpy(&m, e + META, sizeof m);
    return m;
}

static struct rparam param_of(const uint8_t *e, int k)
{
    struct rparam p;
    memcpy(&p, e + meta_of(e).params + (uint32_t)k * sizeof p, sizeof p);
    return p;
}

static const char *text_at(const uint8_t *e, uint32_t at) { return (const char *)e + at; }

/* out of the audio's way and freed */
static void unload(int b)
{
    og_instance *old = inst[b];
    const int nam = captured[b];
    inst[b] = 0;
    captured[b] = 0;
    audio_sync();
    og_free(old);
    if (nam)
        nam_unload(b);
}

/* a new instance with the block's knobs, run once before the audio sees it: the memory of its delay lines is taken on
   the first block, which must not be the audio's */
static void load(int b)
{
    unload(b);
    const uint8_t *e = entry_of(b);
    if (nam_is(e)) {
        if (nam_load(b, e))
            __atomic_store_n(&captured[b], 1, __ATOMIC_RELEASE);
        return;
    }
    og_instance *h = og_new(first_of[menu_of[b]] + model[b]);
    if (!h)
        return;
    for (int k = 0; k < meta_of(e).nparams; k++)
        og_set(h, k, knobs[b][k]);
    og_tempo(h, bpm);
    float silence[2 * FX_FRAMES] = { 0 };
    og_process(h, silence, FX_FRAMES, 1);
    __atomic_store_n(&inst[b], h, __ATOMIC_RELEASE);
}

static void defaults(int b)
{
    const uint8_t *e = entry_of(b);
    for (int k = 0; k < GP_KNOBS; k++)
        knobs[b][k] = k < meta_of(e).nparams ? param_of(e, k).def : 0.0f;
}

static void lane_start(void);

void fx_setup(int installed)
{
    (void)installed;
    vfx_init(0);                /* the panel's questions about installed effects get "none" */
    make_records();
    lane_start();
    while (nam_entry(nnam))         /* scanned before this (main.c) */
        nnam++;
    memset(menu_of, -1, sizeof menu_of);
}

int gp_fx_assign(int b, int menu)
{
    if (menu >= GP_MENUS)
        return -1;
    if (menu == menu_of[b])
        return 0;
    unload(b);
    menu_of[b] = (int8_t)(menu < 0 ? -1 : menu);
    model[b] = 0;
    memset(knobs[b], 0, sizeof knobs[b]);
    if (menu >= 0 && models_of(menu)) {
        defaults(b);
        load(b);
    }
    return 0;
}

int gp_fx_menu(int b) { return menu_of[b]; }
int gp_fx_models(int b) { return menu_of[b] < 0 ? 0 : models_of(menu_of[b]); }
int gp_fx_model(int b) { return model[b]; }
const char *gp_fx_model_name(int b, int i)
{
    const uint8_t *e = entry_at(menu_of[b], i);
    return text_at(e, meta_of(e).name);
}
const char *gp_fx_model_type(int b, int i)
{
    const uint8_t *e = entry_at(menu_of[b], i);
    return text_at(e, meta_of(e).type);
}
int gp_fx_model_cost(int b, int i) { return meta_of(entry_at(menu_of[b], i)).cost; }
uint32_t gp_fx_model_id(int b, int i)
{
    return menu_of[b] == GP_MENU_CAB ? (uint32_t)i : meta_of(entry_at(menu_of[b], i)).id;
}
uint32_t gp_fx_cab_id(int i)
{
    return i >= 0 && i < nof[GP_MENU_CAB] ? records[first_of[GP_MENU_CAB] + i].meta.id : 0;
}

void gp_fx_load(int b, int i)
{
    if (i < 0 || i >= gp_fx_models(b))
        return;
    unload(b);
    model[b] = (uint8_t)i;
    defaults(b);
    load(b);
}

const char *gp_fx_name(int b) { return gp_fx_models(b) ? gp_fx_model_name(b, model[b]) : ""; }
int gp_fx_cost(int b) { return gp_fx_models(b) ? gp_fx_model_cost(b, model[b]) : 0; }

int gp_fx_params(int b)
{
    int n = gp_fx_models(b) ? meta_of(entry_of(b)).nparams : 0;
    return n < GP_PARAMS_MAX ? n : GP_PARAMS_MAX;
}

void gp_fx_param(int b, int k, struct gp_param *out)
{
    const uint8_t *e = entry_of(b);
    const struct rparam p = param_of(e, k);
    *out = (struct gp_param){ .name = text_at(e, p.name), .min = p.min, .max = p.max, .step = p.step,
                              .value = knobs[b][k] };
}

/* the value of parameter k, kept in its range; whether it changed. A capture's knobs are read by nam_process */
int gp_fx_set_knob(int b, int k, float value)
{
    if (!gp_fx_models(b) || k < 0 || k >= meta_of(entry_of(b)).nparams)
        return 0;
    const struct rparam p = param_of(entry_of(b), k);
    value = value < p.min ? p.min : value > p.max ? p.max : value;
    if (knobs[b][k] == value)
        return 0;
    knobs[b][k] = value;
    if (inst[b])
        og_set(inst[b], k, value);
    return 1;
}

void gp_fx_set(int b, int k, float value) { gp_fx_set_knob(b, k, value); }

int gp_fx_turn(int b, int k, int steps)
{
    if (k >= gp_fx_params(b) || !steps)
        return 0;
    struct gp_param p;
    gp_fx_param(b, k, &p);
    return gp_fx_set_knob(b, k, p.value + (float)steps * p.step);
}

void gp_fx_knobs(int b, float out[GP_KNOBS]) { memcpy(out, knobs[b], sizeof knobs[b]); }

void gp_fx_set_knobs(int b, const float in[GP_KNOBS])
{
    for (int k = 0; k < GP_KNOBS; k++)
        gp_fx_set_knob(b, k, in[k]);
}

void gp_fx_enable(int b, int on) { enabled[b] = on ? 1 : 0; }

void gp_fx_order(const uint8_t *blocks, int n, const struct chain_prog *prog)
{
    int next = path_cur ^ 1;
    struct path *p = &paths[next];
    p->n = (uint8_t)n;
    memcpy(p->order, blocks, (size_t)n);
    p->prog = *prog;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    path_cur = (uint8_t)next;
}

void gp_fx_outputs(int mono_r, int off)
{
    audio_set_mono(mono_r);
    no_cab = (uint8_t)off;
}

void gp_fx_tempo(int beats)
{
    bpm = beats;
    for (int b = 0; b < GP_BLOCKS; b++)
        if (inst[b])
            og_tempo(inst[b], bpm);
}

/* the panel's lists. All as installed ones: the panel has the factory's catalogue built in and asks the box for those
   only */
const uint8_t *fx_entry(int menu, int index, int *count, int *installed)
{
    *count = menu >= 0 && menu < GP_MENUS ? models_of(menu) : 0;
    *installed = 1;
    return index >= 0 && index < *count ? entry_at(menu, index) : 0;
}

static void run(uint32_t b, float *io)
{
    og_instance *h = __atomic_load_n(&inst[b], __ATOMIC_ACQUIRE);
    if (h)
        og_process(h, io, FX_FRAMES, enabled[b]);
    else if (__atomic_load_n(&captured[b], __ATOMIC_ACQUIRE))
        nam_process((int)b, io, knobs[b], enabled[b]);
}

struct span { const struct path *path; int pos; uint32_t no_cab; };

static void flush_to_zero(void)
{
#ifdef __aarch64__
    __builtin_aarch64_set_fpcr(__builtin_aarch64_get_fpcr() | 1u << 24);
#endif
}

/* a run of blocks of a lane: a cabinet in it leaves the side without cabinets as it was */
static void run_range(const struct span *s, int pos, int n, float *io)
{
    for (int end = pos + n; pos < end && pos < s->path->n; pos++) {
        uint32_t b = s->path->order[pos];
        if (menu_of[b] != GP_MENU_CAB || !s->no_cab) {
            run(b, io);
        } else if (s->no_cab != 3u) {
            uint32_t dry = s->no_cab - 1u;
            float keep[FX_FRAMES];
            for (int f = 0; f < FX_FRAMES; f++)
                keep[f] = io[2 * f + dry];
            run(b, io);
            for (int f = 0; f < FX_FRAMES; f++)
                io[2 * f + dry] = keep[f];
        }
    }
}

static void run_span(void *ctx, int n, float *io, float *aux)
{
    struct span *s = ctx;
    (void)aux;
    run_range(s, s->pos, n, io);
    s->pos += n;
}

/* The second core: it takes the other lane of a block while the audio thread runs the first one, and is waited for
   before the block goes on. USB interrupts are on CPU 0 and the audio on 3. */
#define LANE_CPU 2
#define LANE_RT  80
static struct {
    uint32_t sent, done;            /* jobs given and finished */
    struct span span;
    int pos, n;
    float *io;
    int ready;
} other;

static void *lane_loop(void *unused)
{
    uint32_t seen = 0;
    (void)unused;
    flush_to_zero();
    for (;;) {
        uint32_t sent = __atomic_load_n(&other.sent, __ATOMIC_ACQUIRE);
        if (sent == seen) {
            syscall(SYS_futex, &other.sent, FUTEX_WAIT_PRIVATE, seen, 0, 0, 0);
            continue;
        }
        seen = sent;
        run_range(&other.span, other.pos, other.n, other.io);
        __atomic_store_n(&other.done, sent, __ATOMIC_RELEASE);
    }
    return 0;
}

static void lane_start(void)
{
    pthread_t t;
    pthread_attr_t a;
    struct sched_param p = { .sched_priority = LANE_RT };
    cpu_set_t cpu;
    pthread_attr_init(&a);
    CPU_ZERO(&cpu);
    CPU_SET(LANE_CPU, &cpu);
    pthread_attr_setaffinity_np(&a, sizeof cpu, &cpu);
    pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&a, SCHED_FIFO);
    pthread_attr_setschedparam(&a, &p);
    other.ready = !pthread_create(&t, &a, lane_loop, 0);
    pthread_attr_destroy(&a);
    if (!other.ready)
        fprintf(stderr, "og: no real-time thread on CPU %d, the lanes run one after the other\n", LANE_CPU);
}

/* A lane whose Full amps answer a block late is matched by holding the other one back as long, or the two would
   comb where they are mixed */
#define HOLD_MAX 2
static void hold(const struct span *s, int pos1, int n1, float *io1, int n2, float *io2)
{
    static float line[HOLD_MAX][2 * FX_FRAMES];
    static int held, at, side;
    int d1 = 0, d2 = 0;
    for (int k = pos1; k < pos1 + n1 + n2 && k < s->path->n; k++) {
        const int b = s->path->order[k];
        if (__atomic_load_n(&captured[b], __ATOMIC_ACQUIRE))
            *(k < pos1 + n1 ? &d1 : &d2) += nam_delay(b);
    }
    int need = d1 < d2 ? d2 - d1 : d1 - d2, which = d1 < d2;
    need = need > HOLD_MAX ? HOLD_MAX : need;
    if (need != held || which != side) {
        memset(line, 0, sizeof line);
        held = need;
        side = which;
        at = 0;
    }
    if (!need)
        return;
    float *io = which ? io1 : io2;
    for (int i = 0; i < 2 * FX_FRAMES; i++) {
        const float x = line[at][i];
        line[at][i] = io[i];
        io[i] = x;
    }
    at = (at + 1) % need;
}

/* one Full a lane: the first that is on */
static void one_full(const struct span *s, int pos, int n)
{
    for (int k = pos, had = 0; k < pos + n && k < s->path->n; k++) {
        const int b = s->path->order[k];
        if (__atomic_load_n(&captured[b], __ATOMIC_ACQUIRE) && enabled[b] && knobs[b][2] >= 0.5f) {
            nam_keep_lite(b, had);
            had = 1;
        }
    }
}

static void run_fork(void *ctx, int n1, float *io1, float *aux1, int n2, float *io2, float *aux2)
{
    struct span *s = ctx;
    (void)aux1, (void)aux2;
    const int from = s->pos;
    one_full(s, from, n1);
    one_full(s, from + n1, n2);
    if (!other.ready) {
        run_span(ctx, n1, io1, aux1);
        run_span(ctx, n2, io2, aux2);
        hold(s, from, n1, io1, n2, io2);
        return;
    }
    other.span = *s;
    other.pos = s->pos + n1;
    other.n = n2;
    other.io = io2;
    const uint32_t job = other.sent + 1;
    __atomic_store_n(&other.sent, job, __ATOMIC_RELEASE);
    syscall(SYS_futex, &other.sent, FUTEX_WAKE_PRIVATE, 1, 0, 0, 0);
    run_range(s, s->pos, n1, io1);
    while (__atomic_load_n(&other.done, __ATOMIC_ACQUIRE) != job) {
#ifdef __aarch64__
        __asm__ volatile("yield");
#endif
    }
    s->pos += n1 + n2;
    hold(s, from, n1, io1, n2, io2);
}

static uint32_t micros(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u);
}

/* as board/gp150/fx.c's: a path in series, or the routing's steps; without a cabinet on an output, the cabinets run
   after the chain, for the other one */
void fx_process(float *io, float *aux)
{
    flush_to_zero();
    const struct path *p = &paths[path_cur];
    const uint32_t n = p->n, t = micros(), off = no_cab;
    int cab = 0;
    for (int b = 0; b < GP_BLOCKS; b++)
        nam_keep_lite(b, 0);
    if (p->prog.n) {
        struct span s = { p, 0, off };
        static float *none[3];
        chain_prog_run_forked(&p->prog, io, aux, none, FX_FRAMES, run_span, run_fork, &s);
    } else {
        for (uint32_t k = 0; k < n; k++) {
            uint32_t b = p->order[k];
            if (menu_of[b] == GP_MENU_CAB && off)
                cab = 1;
            else
                run(b, io);
        }
    }
    if (cab && off != 3u) {
        uint32_t dry = off - 1u;
        float keep[FX_FRAMES];
        for (int f = 0; f < FX_FRAMES; f++)
            keep[f] = io[2 * f + dry];
        for (uint32_t k = 0; k < n; k++)
            if (menu_of[p->order[k]] == GP_MENU_CAB)
                run(p->order[k], io);
        for (int f = 0; f < FX_FRAMES; f++)
            io[2 * f + dry] = keep[f];
    }
    const uint32_t took = micros() - t;
    if (took > peak)
        peak = took;
}

uint32_t fx_load_percent(void)
{
    uint32_t p = peak;
    peak = 0;
    return p * 100u / BLOCK_US;
}
