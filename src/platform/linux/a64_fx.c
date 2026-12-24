/*
 * The effects of the native build of the box (wavebox) behind the interface of ui/gp150/gp_model.h, in place of
 * engine/gp150/fx.c and the factory's modules: the records of the target vfx-arm64 (a64load.h; the GP-150's own modules
 * translated to 64 bits by tools/wavebox/a64pack.py, or any other), the NAM captures (nam_block.c) among the amps and the
 * IRs (ir_conv.c) among the cabs. Each block is an instance of its own; the panel is told of the effects by records in
 * the factory library's format, made here from those of the target.
 *
 * GP_KNOBS is 15 and the screen's list 12: an effect with more parameters keeps the rest at their defaults.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "board/gp150/board.h"
#include "engine/gp150/vfx.h"
#include "fw/bytes.h"
#include "engine/chain.h"
#include "a64load.h"
#include "engine/cabir.h"
#include "linux.h"
#include "ui/gp150/gp_app.h"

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

static int nnam, nir;

/* The effects installed (platform/linux/a64load.h, the SDK's target vfx-arm64): in their menu, the captures after them in
   AMP. What the panel and the presets read of one is the same library entry. */
#define NATIVES 192
static struct native {
    struct record rec;                  /* first: a pointer to it is the entry the lists give */
    const uint8_t *file;                /* the record of the target, kept by vfx.c */
    uint32_t len;
    uint8_t idx[GP_KNOBS];              /* knob k of the list: its place in the array the effect reads */
} natives[NATIVES];
static int nnative;
static uint8_t native_at[GP_MENUS][NATIVES], native_n[GP_MENUS];
static struct a64_module *nmod[GP_BLOCKS];
static uint8_t native_run[GP_BLOCKS];   /* which of `natives` the block runs */
static int8_t menu_of[GP_BLOCKS];
static uint8_t model[GP_BLOCKS], enabled[GP_BLOCKS];
static uint8_t captured[GP_BLOCKS];             /* the block runs a NAM capture */
static uint8_t convolving[GP_BLOCKS];           /* the block runs a user IR (ir_conv.c) */
static float knobs[GP_BLOCKS][GP_KNOBS];
static int bpm = 120;
static struct path {
    uint8_t n, order[GP_BLOCKS];
    struct chain_prog prog;
} paths[2];
static volatile uint8_t path_cur, no_cab;
static volatile uint32_t peak;

/* model i of a menu: the installed effects and, among the amps, the captures after them, among the cabs, the IRs */
static const uint8_t *entry_at(int menu, int i)
{
    if (menu == NAM_MENU) {
        if (i < nnam)
            return nam_entry(i);
        i -= nnam;
    }
    if (menu == CAB_MENU) {
        if (i < nir)
            return irc_entry(i);
        i -= nir;
    }
    return i < native_n[menu] ? (const uint8_t *)&natives[native_at[menu][i]].rec : 0;
}

static int models_of(int menu) { return (menu == NAM_MENU ? nnam : 0) + (menu == CAB_MENU ? nir : 0) + native_n[menu]; }

static struct meta meta_of(const uint8_t *e);

/* which of the installed effects an entry is; -1 = none of them */
static int native_of_entry(const uint8_t *e)
{
    if (e < (const uint8_t *)natives || e >= (const uint8_t *)(natives + nnative))
        return -1;
    return (int)((const struct native *)e - natives);
}

int vfx_native_check(const uint8_t *record, uint32_t len, uint32_t id, int block)
{
    struct a64_info info;
    return !a64_check(record, len, &info) && info.id == id && info.block == block;
}

/* WAVEOD_VFX_BENCH=1: each installed effect loaded, run on a signal with its knobs at their defaults and moved, and
   timed (on the thread that calls: the audio's block is 1333 us) */
static void native_bench(void)
{
    for (int n = 0; n < nnative; n++) {
        struct a64_module *m = a64_load(natives[n].file, natives[n].len);
        float hk[A64_KNOBS] = { 0 }, io[2 * FX_FRAMES];
        if (!m) {
            printf("vfx bench: %-24s did not load\n", natives[n].rec.name);
            continue;
        }
        for (int k = 0; k < natives[n].rec.meta.nparams; k++)
            hk[natives[n].idx[k]] = natives[n].rec.param[k].def;
        a64_init(m, hk, 500);
        uint64_t total = 0, worst = 0;
        int bad = 0, blocks = 4000;
        float peak = 0.0f;
        for (int b = 0; b < blocks; b++) {
            if (b == blocks / 2)                        /* the knobs moved to the top of their ranges */
                for (int k = 0; k < natives[n].rec.meta.nparams; k++)
                    hk[natives[n].idx[k]] = natives[n].rec.param[k].max;
            for (int f = 0; f < FX_FRAMES; f++)
                io[2 * f] = io[2 * f + 1] = 0.4f * sinf(0.0301f * (float)(b * FX_FRAMES + f));
            struct timespec t0, t1;
            clock_gettime(CLOCK_MONOTONIC, &t0);
            a64_process(m, io, FX_FRAMES, hk, 1, 500);
            clock_gettime(CLOCK_MONOTONIC, &t1);
            uint64_t us = (uint64_t)((t1.tv_sec - t0.tv_sec) * 1000000000LL + (t1.tv_nsec - t0.tv_nsec));
            total += us;
            worst = us > worst ? us : worst;
            for (int i = 0; i < 2 * FX_FRAMES; i++) {
                if (!(io[i] == io[i]) || io[i] > 1e6f || io[i] < -1e6f)
                    bad++;
                else if (io[i] > peak)
                    peak = io[i];
            }
        }
        printf("vfx bench: %-24s mean %6.1f us, worst %6.1f us of %u, peak %.3f%s\n", natives[n].rec.name,
               (double)total / blocks / 1000.0, (double)worst / 1000.0, BLOCK_US, (double)peak, bad ? "  NOT FINITE" : "");
        a64_free(m);
    }
}

/* the entry of one record in natives[at] */
static void fill_native(int at, const uint8_t *file, uint32_t len, const struct a64_info *infop)
{
    static const uint8_t units[] = { 0, 30, 39, 25, 34, 0, 0, 34, 183 };   /* enum vfx_unit -> vfx.c's display codes */
    const struct a64_info info = *infop;
    struct native *n = &natives[at];
    struct record *r = &n->rec;
    const int nk = info.nknobs < GP_KNOBS ? info.nknobs : GP_KNOBS;
    r->meta.id = info.id;
    r->meta.name = offsetof(struct record, name);
    r->meta.type = r->meta.link = offsetof(struct record, type);
    r->meta.cost = info.cost;
    r->meta.nparams = (uint16_t)nk;
    r->meta.params = offsetof(struct record, param);
    snprintf(r->name, sizeof r->name, "%s", info.name);
    snprintf(r->type, sizeof r->type, "%s", info.category[0] ? info.category : "VFX");   /* its own category */
    for (int k = 0; k < nk; k++) {
        const struct a64_knob *p = &info.knob[k];
        memcpy(r->param_name[k], p->name, sizeof r->param_name[k]);
        r->param[k].name = (uint32_t)(offsetof(struct record, param_name) + 24u * (unsigned)k);
        r->param[k].min = p->min;
        r->param[k].max = p->max;
        r->param[k].step = p->step;
        r->param[k].def = p->def;
        r->param[k].knob = p->idx < GP_KNOBS ? p->idx : (uint8_t)k;
        r->param[k].unit = p->unit < sizeof units ? units[p->unit] : 0;
        n->idx[k] = p->idx;
    }
    n->file = file;
    n->len = len;
}

/* one record of the target vfx-arm64 (kept by the caller for good) as an entry in the list of its menu; 0 = left out */
static int add_native(const uint8_t *file, uint32_t len, int menu)
{
    struct a64_info info;
    if (nnative >= NATIVES || menu < 0 || menu >= GP_MENUS || a64_check(file, len, &info))
        return 0;
    for (int m = 0; m < models_of(menu); m++)
        if (meta_of(entry_at(menu, m)).id == info.id)
            return 0;
    fill_native(nnative, file, len, &info);
    native_at[menu][native_n[menu]] = (uint8_t)nnative;      /* the lists are read by other threads: filled before they grow */
    __atomic_thread_fence(__ATOMIC_RELEASE);
    nnative++;
    native_n[menu]++;
    return 1;
}

#ifdef WAVEOD_DESKTOP                /* nothing to convert: vfx.c takes no container of the GP-150 */
int vfx_native_convert(const uint8_t *c, uint32_t len, uint8_t *out, uint32_t room)
{
    (void)c, (void)len, (void)out, (void)room;
    return 0;
}
#else
/* a container of the target gp150 as the container of vfx-arm64, by tools/wavebox/a64convert.py (python3-capstone and binutils on
   the box: 1 to 3 s). The result is kept in a64cache/ by the container's CRC and size, so only a new effect is converted */
static int cache_read(const char *path, uint8_t *out, uint32_t room)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    size_t n = fread(out, 1, room, f);
    fclose(f);
    return n >= 64 && !memcmp(out, "VFX", 4) && rd32(out + 8) == n ? (int)n : 0;
}

int vfx_native_convert(const uint8_t *c, uint32_t len, uint8_t *out, uint32_t room)
{
    const char *dir = getenv("WAVEOD_A64_CACHE"), *script = getenv("WAVEOD_A64_CONVERT");
    if (!dir)
        dir = "a64cache";
    if (!script)
        script = "a64/a64convert.py";
    char key[320], in[320], made[320];
    snprintf(key, sizeof key, "%s/%08x-%u.vfx64", dir, rd32(c + 12), len);
    int n = cache_read(key, out, room);
    if (n)
        return n;
    mkdir(dir, 0755);
    snprintf(in, sizeof in, "%s/%08x-%u.in", dir, rd32(c + 12), len);
    snprintf(made, sizeof made, "%s/%08x.vfx64", dir, rd32(c + 36));
    FILE *f = fopen(in, "wb");
    if (!f || fwrite(c, 1, len, f) != len) {
        if (f)
            fclose(f);
        return 0;
    }
    fclose(f);
    int status = -1;
    pid_t pid = fork();
    if (pid == 0) {
        execlp("python3", "python3", "-I", script, in, dir, "--container", (char *)0);
        _exit(127);
    }
    if (pid > 0 && waitpid(pid, &status, 0) < 0)
        status = -1;
    remove(in);
    n = status == 0 ? cache_read(made, out, room) : 0;
    remove(made);
    snprintf(made, sizeof made, "%s/%08x.va64", dir, rd32(c + 36));
    remove(made);                       /* a64convert.py leaves the record beside the container */
    if (!n) {
        fprintf(stderr, "vfx: an effect of the GP-150 (%.23s) could not be converted, left out\n", (const char *)c + 40);
        return 0;
    }
    if ((f = fopen(key, "wb"))) {
        fwrite(out, 1, (size_t)n, f);
        fclose(f);
    }
    printf("vfx: %.23s converted from the GP-150's\n", (const char *)c + 40);
    return n;
}

#endif

static int by_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

#ifndef WAVEOD_DESKTOP
/* the records (*.va64) in a folder: WAVEOD_VFX_DIR, else "vfx-a64" beside the program. They are not in the store's slots, so
   they are not limited by them (tools/wavebox/a64pack.py makes them) */
static void load_native_dir(void)
{
    const char *dir = getenv("WAVEOD_VFX_DIR");
    if (!dir)
        dir = "vfx-a64";
    DIR *d = opendir(dir);
    if (!d)
        return;
    char *names[NATIVES * 2];
    int n = 0, added = 0;
    for (struct dirent *e; (e = readdir(d)) && n < (int)(sizeof names / sizeof *names);) {
        size_t l = strlen(e->d_name);
        if (l > 5 && !strcmp(e->d_name + l - 5, ".va64"))
            names[n++] = strdup(e->d_name);
    }
    closedir(d);
    qsort(names, (size_t)n, sizeof *names, by_name);
    for (int i = 0; i < n; i++) {
        char path[512];
        snprintf(path, sizeof path, "%s/%s", dir, names[i]);
        free(names[i]);
        FILE *f = fopen(path, "rb");
        if (!f)
            continue;
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t *rec = len > 0 && len < (4 << 20) ? malloc((size_t)len) : 0;
        struct a64_info info;
        if (rec && fread(rec, 1, (size_t)len, f) == (size_t)len && !a64_check(rec, (uint32_t)len, &info) &&
            add_native(rec, (uint32_t)len, vfx_menu(info.block))) {
            added++;
            rec = 0;
        } else if (rec) {
            fprintf(stderr, "vfx: %s is not loadable or already listed, left out\n", path);
        }
        free(rec);
        fclose(f);
    }
    if (added)
        printf("vfx: %d effects from %s\n", added, dir);
}

#endif

/* the installed effects, read from the slots (vfx_init) and from the folder: an entry for each, in the list of its menu */
static void make_natives(void)
{
    for (int i = 0; i < vfx_count(); i++) {
        int menu;
        const uint8_t *file = vfx_entry(i, &menu);
        if (!add_native(file, rd32(file + 8), menu))
            fprintf(stderr, "vfx: an installed effect is not loadable or already listed, left out\n");
    }
#ifndef WAVEOD_DESKTOP
    load_native_dir();
#endif
    if (nnative)
        printf("vfx: %d installed effects\n", nnative);
    if (nnative && getenv("WAVEOD_VFX_BENCH"))
        native_bench();
}
static void load(int b);

/* an effect installed again with another content: the entry of its place in the list is now a new one (the position, so what
   the presets hold, stays), and the blocks that run it get the new version. The old entry and its record stay as they are
   until the next start: a block or the panel may still read them. 0 = left out */
static int replace_native(const uint8_t *file, uint32_t len, int menu)
{
    struct a64_info info;
    if (nnative >= NATIVES || menu < 0 || menu >= GP_MENUS || a64_check(file, len, &info))
        return 0;
    int pos = -1;
    for (int m = 0; m < native_n[menu] && pos < 0; m++)
        if (natives[native_at[menu][m]].rec.meta.id == info.id)
            pos = m;
    if (pos < 0)
        return 0;
    const int old = native_at[menu][pos], now = nnative;
    const int old_knobs = natives[old].rec.meta.nparams;
    fill_native(now, file, len, &info);
    native_at[menu][pos] = (uint8_t)now;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    nnative++;
    for (int b = 0; b < GP_BLOCKS; b++) {
        if (menu_of[b] != menu || !nmod[b] || native_run[b] != old)
            continue;
        for (int k = old_knobs; k < natives[now].rec.meta.nparams; k++)     /* a knob the old version did not have */
            knobs[b][natives[now].rec.param[k].knob] = natives[now].rec.param[k].def;
        for (int k = 0; k < natives[now].rec.meta.nparams; k++) {
            const struct rparam *p = &natives[now].rec.param[k];
            float *v = &knobs[b][p->knob];
            *v = *v < p->min ? p->min : *v > p->max ? p->max : *v;
        }
        load(b);
    }
    return 1;
}

/* the effects installed since the start, in the lists with no restart: what the slots hold now, the new ones converted
   (vfx_native_convert, 1 to 3 s each) and listed after the others; those installed again with another content take the
   place of the version listed, in the blocks that run it too. The count of those added or replaced */
int fx_reload(void)
{
    int before = vfx_count(), added = 0;
    vfx_refresh();
    for (int i = before; i < vfx_count(); i++) {
        int menu;
        const uint8_t *file = vfx_entry(i, &menu);
        if (vfx_older(i) >= 0 ? replace_native(file, rd32(file + 8), menu) : add_native(file, rd32(file + 8), menu))
            added++;
        else
            fprintf(stderr, "vfx: a new effect is not loadable or already listed, left out\n");
    }
    if (added)
        printf("vfx: %d new or replaced effects, listed with no restart\n", added);
    return added;
}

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
    struct a64_module *native = nmod[b];
    const int nam = captured[b], conv = convolving[b];
    captured[b] = 0;
    convolving[b] = 0;
    nmod[b] = 0;
    audio_sync();
    if (native)
        a64_free(native);
    if (nam)
        nam_unload(b);
    if (conv)
        irc_unload(b);
}

/* a new instance with the block's knobs, run once before the audio sees it: the memory of its delay lines is taken on
   the first block, which must not be the audio's */
static void load(int b)
{
    unload(b);
    const uint8_t *e = entry_of(b);
    const int n = native_of_entry(e);
    if (n >= 0) {
        struct a64_module *m = a64_load(natives[n].file, natives[n].len);
        if (!m) {
            fprintf(stderr, "vfx: %s did not load\n", natives[n].rec.name);
            return;
        }
        float hk[A64_KNOBS] = { 0 }, silence[2 * FX_FRAMES] = { 0 };
        for (int k = 0; k < meta_of(e).nparams; k++)
            hk[natives[n].idx[k]] = knobs[b][natives[n].rec.param[k].knob];
        a64_init(m, hk, 60000u / (unsigned)bpm);
        a64_process(m, silence, FX_FRAMES, hk, 1, 60000u / (unsigned)bpm);
        native_run[b] = (uint8_t)n;
        __atomic_store_n(&nmod[b], m, __ATOMIC_RELEASE);
        return;
    }
    if (nam_is(e)) {
        if (nam_load(b, e))
            __atomic_store_n(&captured[b], 1, __ATOMIC_RELEASE);
        return;
    }
    if (irc_is(e)) {
        if (irc_load(b, e))
            __atomic_store_n(&convolving[b], 1, __ATOMIC_RELEASE);
        return;
    }
}

static void defaults(int b)
{
    const uint8_t *e = entry_of(b);
    memset(knobs[b], 0, sizeof knobs[b]);
    for (int k = 0; k < meta_of(e).nparams && k < GP_KNOBS; k++)
        knobs[b][param_of(e, k).knob] = param_of(e, k).def;
}

static void lane_start(void);

void fx_setup(int installed)
{
    (void)installed;
    vfx_init(1);                /* the installed effects (platform/linux/a64load.h) */
    lane_start();
    while (nam_entry(nnam))         /* scanned before this (main.c) */
        nnam++;
    irc_setup();
    while (irc_entry(nir))
        nir++;
    make_natives();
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
    return e ? text_at(e, meta_of(e).name) : "";
}
const char *gp_fx_model_type(int b, int i)
{
    const uint8_t *e = entry_at(menu_of[b], i);
    return e ? text_at(e, meta_of(e).type) : "";
}
int gp_fx_model_cost(int b, int i)
{
    const uint8_t *e = entry_at(menu_of[b], i);
    return e ? meta_of(e).cost : 0;
}
uint32_t gp_fx_model_id(int b, int i)
{
    const uint8_t *e = entry_at(menu_of[b], i);
    return menu_of[b] == GP_MENU_CAB ? (uint32_t)i : e ? meta_of(e).id : 0;
}
uint32_t gp_fx_cab_id(int i)
{
    const uint8_t *e = i >= 0 && i < models_of(GP_MENU_CAB) ? entry_at(GP_MENU_CAB, i) : 0;     /* a user IR, an installed cab */
    return e ? meta_of(e).id : 0;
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
                              .value = knobs[b][p.knob] };
}

int gp_fx_param_knob(int b, int k) { return k >= 0 && k < gp_fx_params(b) ? param_of(entry_of(b), k).knob : -1; }

int gp_fx_items(int menu) { return menu >= 0 && menu < GP_MENUS ? models_of(menu) : 0; }

int gp_fx_item(int menu, int i, struct gp_item *out)
{
    if (i < 0 || i >= gp_fx_items(menu))
        return 0;
    const uint8_t *e = entry_at(menu, i);
    out->name = text_at(e, meta_of(e).name);
    out->type = text_at(e, meta_of(e).type);
    out->id = meta_of(e).id;                    /* a cabinet's too: gp_fx_cab_id */
    out->cost = meta_of(e).cost;
    out->n = 0;
    for (int k = 0; k < meta_of(e).nparams && k < GP_PARAMS_MAX && k < GP_KNOBS; k++) {
        const struct rparam p = param_of(e, k);
        out->param[out->n++] = (typeof(out->param[0])){ text_at(e, p.name), p.min, p.max, p.step, p.def, p.knob, p.sync };
    }
    for (int k = 0; k < out->n; k++) {          /* the record's sync names a knob of the module; here a parameter is its place k */
        uint8_t s = out->param[k].sync, to = 0;
        for (int j = 0; s && j < out->n; j++)
            if (param_of(e, j).knob == (s & 15))
                to = (uint8_t)((s & 0xf0) | j);
        out->param[k].sync = to;
    }
    return 1;
}

int gp_fx_peek(int menu, int index, uint32_t id, struct gp_peek *out)
{
    const uint8_t *e = 0;
    int n = menu >= 0 && menu < GP_MENUS ? models_of(menu) : 0;
    if (menu == GP_MENU_CAB)
        e = index >= 0 && index < n ? entry_at(menu, index) : 0;
    for (int i = 0; !e && i < n; i++)
        if (meta_of(entry_at(menu, i)).id == id)
            e = entry_at(menu, i);
    if (!e && index >= 0 && index < n)
        e = entry_at(menu, index);
    if (!e)
        return 0;
    out->name = text_at(e, meta_of(e).name);
    out->n = 0;
    for (int k = 0; k < meta_of(e).nparams && k < GP_PARAMS_MAX && k < GP_KNOBS; k++) {
        const struct rparam p = param_of(e, k);
        out->knob[out->n] = p.knob;
        out->param[out->n++] = (struct gp_param){ .name = text_at(e, p.name), .min = p.min, .max = p.max, .step = p.step,
                                                  .value = p.def };
    }
    return 1;
}

/* parameter k at `value`, kept in its range; whether it changed */
static int set_param(int b, int k, float value)
{
    if (!gp_fx_models(b) || k < 0 || k >= gp_fx_params(b))
        return 0;
    const struct rparam p = param_of(entry_of(b), k);
    value = value < p.min ? p.min : value > p.max ? p.max : value;
    if (knobs[b][p.knob] == value)
        return 0;
    knobs[b][p.knob] = value;
    return 1;
}

/* by the knob's place in the array (what the presets, the scenes and the editors name) */
int gp_fx_set_knob(int b, int knob, float value)
{
    for (int k = 0; k < gp_fx_params(b); k++)
        if (param_of(entry_of(b), k).knob == knob)
            return set_param(b, k, value);
    return 0;
}

void gp_fx_set(int b, int k, float value) { set_param(b, k, value); }

int gp_fx_turn(int b, int k, int steps)
{
    if (k >= gp_fx_params(b) || !steps)
        return 0;
    struct gp_param p;
    gp_fx_param(b, k, &p);
    return set_param(b, k, p.value + (float)steps * p.step);
}

void gp_fx_knobs(int b, float out[GP_KNOBS]) { memcpy(out, knobs[b], sizeof knobs[b]); }

void gp_fx_set_knobs(int b, const float in[GP_KNOBS])
{
    /* a cabinet of a preset made here with no values (its High Cut below the range): the defaults, not silence */
    const int blank = gp_fx_models(b) && irc_is(entry_of(b)) && in[CABIR_KNOB_HIGH_CUT] < 2000.0f;
    for (int k = 0; k < gp_fx_params(b); k++) {
        const struct rparam p = param_of(entry_of(b), k);
        set_param(b, k, blank ? p.def : in[p.knob]);
    }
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
    struct a64_module *m = __atomic_load_n(&nmod[b], __ATOMIC_ACQUIRE);
    if (m) {
        const struct native *n = &natives[native_run[b]];
        float hk[A64_KNOBS] = { 0 };
        for (int k = 0; k < n->rec.meta.nparams; k++)
            hk[n->idx[k]] = knobs[b][n->rec.param[k].knob];
        a64_process(m, io, FX_FRAMES, hk, enabled[b], 60000u / (unsigned)bpm);
    } else if (__atomic_load_n(&captured[b], __ATOMIC_ACQUIRE)) {
        nam_process((int)b, io, knobs[b], enabled[b]);
    } else if (__atomic_load_n(&convolving[b], __ATOMIC_ACQUIRE)) {
        irc_process((int)b, io, knobs[b], enabled[b]);
    }
}

struct span { const struct path *path; int pos; uint32_t no_cab; };

static void flush_to_zero(void)
{
#ifdef __aarch64__
    __builtin_aarch64_set_fpcr(__builtin_aarch64_get_fpcr() | 1u << 24);
#elif defined(__x86_64__)
    __builtin_ia32_ldmxcsr(__builtin_ia32_stmxcsr() | 0x8040u);      /* flush to zero, denormals are zero */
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

/* as engine/gp150/fx.c's: a path in series, or the routing's steps; without a cabinet on an output, the cabinets run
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
