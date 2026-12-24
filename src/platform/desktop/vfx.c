/*
 * The VFX effects of a folder as blocks of waveod's (sdk/wvfx.h), so that the rig lists and runs them like its own.
 * A .vfx file is JSON; its build for the target vfx-x86_64 is a container whose record platform/linux/a64load.c loads.
 * The block's id comes from the effect's, so a preset finds it again, and shows it missing without its file.
 *
 * A block has no call for when a chain lets it go: each chain position keeps its last INSTANCES loaded effects, more
 * than the chains that can be playing at once (the one loaded and a spillover's tail).
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "desktop.h"
#include "fw/bytes.h"
#include "fw/crc32.h"
#include "platform/linux/a64load.h"
#include "sdk/wvfx.h"

#define EFFECTS     64
#define INSTANCES   4
#define SLOTS       12
#define FILE_MAX_BYTES  (32u << 20)
#define HEADER      64u                 /* of a container: docs in the SDK, and engine/gp150/vfx.c */

static struct effect {
    struct wvfx_desc desc;
    struct wvfx_param param[WVFX_MAX_PARAMS];
    struct a64_info info;
    uint8_t *file;                      /* the container, kept: the record and its option names are in it */
    const uint8_t *record;
    uint32_t len;
    char unit[WVFX_MAX_PARAMS][24];
} effects[EFFECTS];
static int neffects;

static struct { struct a64_module *m[INSTANCES]; int next; } held[SLOTS];
struct state { struct a64_module *m; };

static int load(int k, void *state, const struct wvfx_env *env, const float *knobs)
{
    struct state *s = state;
    int slot = env->slot < SLOTS ? env->slot : 0;
    struct a64_module **at = &held[slot].m[held[slot].next];
    held[slot].next = (held[slot].next + 1) % INSTANCES;
    a64_free(*at);
    *at = s->m = a64_load(effects[k].record, effects[k].len);
    if (!s->m)
        return WVFX_ERR_NO_MEMORY;
    a64_init(s->m, knobs, 500);         /* the tempo comes with every block */
    return 0;
}

static void process(void *state, const struct wvfx_io *io)
{
    struct state *s = state;
    a64_process(s->m, io->io, io->frames, io->knobs, io->enabled, io->beat_ms);
}

/* a block's init is not told which block it is: one function for each place */
#define F(n) static int init_##n(void *s, void *b, const struct wvfx_env *e, const float *k) { return load(n, s, e, k); }
#define TEN(t) F(t##0) F(t##1) F(t##2) F(t##3) F(t##4) F(t##5) F(t##6) F(t##7) F(t##8) F(t##9)
F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7) F(8) F(9)
TEN(1) TEN(2) TEN(3) TEN(4) TEN(5)
F(60) F(61) F(62) F(63)
#undef F
#define F(n) init_##n,
static int (*const inits[EFFECTS])(void *, void *, const struct wvfx_env *, const float *) = {
    F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7) F(8) F(9)
    TEN(1) TEN(2) TEN(3) TEN(4) TEN(5)
    F(60) F(61) F(62) F(63)
};
#undef F
#undef TEN

int desktop_vfx_count(void) { return neffects; }

const struct wvfx_desc *desktop_vfx_block(int i) { return i >= 0 && i < neffects ? &effects[i].desc : 0; }

/* ---------------------------------------------------------------- the file */

static const char *space(const char *p)
{
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
        p++;
    return p;
}

/* past the JSON value at p, or 0 */
static const char *skip(const char *p)
{
    int depth = 0;
    p = space(p);
    do {
        if (*p == '"') {
            for (p++; *p && *p != '"'; p++)
                if (*p == '\\' && p[1])
                    p++;
            if (!*p++)
                return 0;
        } else if (*p == '{' || *p == '[') {
            depth++, p++;
        } else if (*p == '}' || *p == ']') {
            depth--, p++;
        } else if (!*p) {
            return 0;
        } else if (depth) {
            p++;
        } else {
            while (*p && !strchr(",}] \n\r\t", *p))
                p++;
        }
    } while (depth > 0);
    return p;
}

/* the value of `key` in the object at p, or 0 */
static const char *member(const char *p, const char *key)
{
    size_t n = strlen(key);
    p = space(p);
    if (*p++ != '{')
        return 0;
    for (;;) {
        p = space(p);
        const char *k = p, *end = *p == '"' ? skip(p) : 0;
        if (!end || *(p = space(end)) != ':')
            return 0;
        p = space(p + 1);
        if ((size_t)(end - k) == n + 2 && !memcmp(k + 1, key, n))
            return p;
        if (!(p = skip(p)) || *(p = space(p)) != ',')
            return 0;
        p++;
    }
}

/* the base64 string at p decoded in place of `out` (room for 3/4 of it); the length */
static uint32_t base64(const char *p, uint8_t *out)
{
    uint32_t bits = 0, n = 0;
    int have = 0;
    for (p++; *p && *p != '"' && *p != '='; p++) {
        int v = *p >= 'A' && *p <= 'Z' ? *p - 'A' : *p >= 'a' && *p <= 'z' ? *p - 'a' + 26
              : *p >= '0' && *p <= '9' ? *p - '0' + 52 : *p == '+' ? 62 : *p == '/' ? 63 : -1;
        if (v < 0)
            continue;                   /* a '\' of an escaped '/' */
        bits = bits << 6 | (uint32_t)v;
        if ((have += 6) >= 8)
            out[n++] = (uint8_t)(bits >> (have -= 8));
    }
    return n;
}

/* the container of the x86-64 build in the .vfx text, or 0 */
static uint8_t *container(const char *json, uint32_t *len)
{
    const char *p = member(json, "builds");
    if (!p || *p++ != '[')
        return 0;
    while (*(p = space(p)) == '{') {
        const char *target = member(p, "target"), *binary = member(p, "binary");
        const char *data = binary ? member(binary, "data") : 0;
        if (target && data && *data == '"' && !strncmp(target, "\"vfx-x86_64\"", 12)) {
            uint8_t *out = malloc(strlen(data) * 3 / 4 + 4);
            if (out)
                *len = base64(data, out);
            return out;
        }
        if (!(p = skip(p)) || *(p = space(p)) != ',')
            break;
        p++;
    }
    return 0;
}

/* 0 = added, else why not */
static const char *add(uint8_t *c, uint32_t n)
{
    static const uint8_t target[16] = "vfx-x86_64", zero[4];
    static const uint8_t menus[] = { WVFX_DYN, WVFX_FX, WVFX_WAH, WVFX_DRV, WVFX_AMP,   /* gate pre wah drive amp */
                                     WVFX_EQ, WVFX_MOD, WVFX_DLY, WVFX_RVB };           /* eq mod delay reverb */
    if (neffects >= EFFECTS)
        return "no room for more effects";
    if (n < HEADER || memcmp(c, "VFX", 4) || rd32(c + 8) != n || rd16(c + 6) < HEADER || rd16(c + 6) >= n ||
        memcmp(c + 16, target, sizeof target) || rd16(c + 32) != 1 ||
        crc32(crc32(crc32(0, c, 12), zero, 4), c + 16, n - 16) != rd32(c + 12))
        return "not a container of vfx-x86_64";
    struct effect *e = &effects[neffects];
    e->file = c;
    e->record = c + rd16(c + 6);
    e->len = n - rd16(c + 6);
    const char *why = a64_check(e->record, e->len, &e->info);
    if (why)
        return why;
    if (e->info.block >= sizeof menus)
        return "of a block this program has not";
    uint8_t menu = menus[e->info.block];
    uint32_t id = WVFX_ID(menu, 0x8000u | ((e->info.id ^ e->info.id >> 15) & 0x7fffu));    /* past waveod's numbers */
    for (int i = 0; i < neffects; i++)
        if (effects[i].desc.id == id)
            return "already there";
    int np = e->info.nknobs < WVFX_MAX_PARAMS ? e->info.nknobs : WVFX_MAX_PARAMS;
    for (int i = 0; i < np; i++) {
        const struct a64_knob *k = &e->info.knob[i];
        struct wvfx_param *q = &e->param[i];
        *q = (struct wvfx_param){ k->name, k->min, k->max, k->step, k->def,
                                  k->idx < WVFX_KNOBS ? k->idx : (uint8_t)i, WVFX_FMT_NUMBER, 0, 0, 0, 0 };
        if (k->options)
            q->options = (const char *)e->record + k->options;
        if (k->suffix[0] && !strchr(k->suffix, '%')) {
            snprintf(e->unit[i], sizeof e->unit[i], "%%.%df %.7s", k->step < 0.1f ? 2 : k->step < 1.0f, k->suffix);
            q->unit = e->unit[i];
        }
        if ((k->flags & 1) && k->sync < np)                             /* VFX_TEMPO_SYNCED: its switch */
            q->sync = (uint8_t)(0x10 | k->sync);
    }
    for (int i = 0; i < np; i++)                                        /* and the switch, the knob it syncs */
        if ((e->param[i].sync & 0xf0) == 0x10)
            e->param[e->param[i].sync & 0x0f].sync = (uint8_t)(0x20 | i);
    e->desc = (struct wvfx_desc){ .magic = WVFX_MAGIC, .abi = WVFX_ABI, .id = id, .menu = menu, .nparams = (uint8_t)np,
                                  .name = e->info.name, .category = e->info.category, .params = e->param,
                                  .state_size = sizeof(struct state), .init = inits[neffects], .process = process };
    neffects++;
    return 0;
}

static int is_vfx(const struct dirent *d)
{
    size_t n = strlen(d->d_name);
    return n > 4 && !strcmp(d->d_name + n - 4, ".vfx");
}

void desktop_vfx_scan(const char *dir)
{
    struct dirent **list;
    int n = scandir(dir, &list, is_vfx, alphasort);     /* a fixed order: the menus' */
    if (n < 0) {
        perror(dir);
        return;
    }
    for (int i = 0; i < n; i++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, list[i]->d_name);
        free(list[i]);
        FILE *f = fopen(path, "rb");
        char *text = malloc(FILE_MAX_BYTES + 1);
        size_t got = f && text ? fread(text, 1, FILE_MAX_BYTES, f) : 0;
        uint32_t len = 0;
        uint8_t *c = 0;
        if (text) {
            text[got] = 0;
            c = container(text, &len);
        }
        const char *why = c ? add(c, len) : "no build for vfx-x86_64";
        if (why) {
            fprintf(stderr, "vfx: %s: %s\n", path, why);
            free(c);
        }
        free(text);
        if (f)
            fclose(f);
    }
    free(list);
    printf("vfx: %d effects from %s\n", neffects, dir);
}
