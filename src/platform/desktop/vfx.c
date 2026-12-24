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
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "desktop.h"
#include "fw/bytes.h"
#include "fw/crc32.h"
#include "json.h"
#include "platform/linux/a64load.h"
#include "sdk/wvfx.h"

#define EFFECTS     256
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
    uint8_t imported;                   /* from the folder's imported/ */
} effects[EFFECTS];
static int neffects;
static uint32_t tried;                  /* the id of the last one add() read */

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
#define F(n) static int init_##n(void *s, void *b, const struct wvfx_env *e, const float *k) { return load(0x##n, s, e, k); }
#define ROW(h) F(h##0) F(h##1) F(h##2) F(h##3) F(h##4) F(h##5) F(h##6) F(h##7) \
               F(h##8) F(h##9) F(h##a) F(h##b) F(h##c) F(h##d) F(h##e) F(h##f)
#define ALL ROW(0) ROW(1) ROW(2) ROW(3) ROW(4) ROW(5) ROW(6) ROW(7) ROW(8) ROW(9) ROW(a) ROW(b) ROW(c) ROW(d) ROW(e) ROW(f)
ALL
#undef F
#define F(n) init_##n,
static int (*const inits[])(void *, void *, const struct wvfx_env *, const float *) = { ALL };
#undef F
#undef ROW
#undef ALL
_Static_assert(sizeof inits / sizeof inits[0] == EFFECTS, "a function for each place");

uint32_t desktop_vfx_id(int menu, uint32_t id)
{
    return WVFX_ID(menu, 0x8000u | ((id ^ id >> 15) & 0x7fffu));       /* past waveod's numbers */
}

int desktop_vfx_count(void) { return neffects; }

int desktop_vfx_imported(uint32_t id)
{
    for (int i = 0; i < neffects; i++)
        if (effects[i].desc.id == id)
            return effects[i].imported;
    return 0;
}

const struct wvfx_desc *desktop_vfx_block(int i) { return i >= 0 && i < neffects ? &effects[i].desc : 0; }

/* ---------------------------------------------------------------- the file */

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
    const char *p = json_member(json, "builds");
    if (!p || *p++ != '[')
        return 0;
    while (*(p = json_space(p)) == '{') {
        const char *target = json_member(p, "target"), *binary = json_member(p, "binary");
        const char *data = binary ? json_member(binary, "data") : 0;
        if (target && data && *data == '"' && !strncmp(target, "\"vfx-x86_64\"", 12)) {
            uint8_t *out = malloc(strlen(data) * 3 / 4 + 4);
            if (out)
                *len = base64(data, out);
            return out;
        }
        if (!(p = json_skip(p)) || *(p = json_space(p)) != ',')
            break;
        p++;
    }
    return 0;
}

/* a file sealed to this computer (market_helper.py): opened into a new buffer, or 0 (another computer's, or damaged) */
static uint8_t *unseal(const uint8_t *file, size_t size, uint32_t *len)
{
    enum { HEAD = 4 + 16, TAG = 32 };
    gchar *id = 0;
    gsize id_len = 0, got = 32;
    uint8_t key[32], sum[32], block[32];
    if (size <= HEAD + TAG || (!g_file_get_contents("/etc/machine-id", &id, &id_len, 0) &&
                               !g_file_get_contents("/var/lib/dbus/machine-id", &id, &id_len, 0)))
        return 0;
    g_strchomp(id);
    GHmac *h = g_hmac_new(G_CHECKSUM_SHA256, (const guchar *)id, strlen(id));
    g_hmac_update(h, (const guchar *)"waveod-vfx-1", -1);
    g_hmac_get_digest(h, key, &got);
    g_hmac_unref(h);
    g_free(id);
    const uint8_t *nonce = file + 4, *body = file + HEAD;
    const size_t n = size - HEAD - TAG;
    h = g_hmac_new(G_CHECKSUM_SHA256, key, sizeof key);
    g_hmac_update(h, (const guchar *)"tag", 3);
    g_hmac_update(h, nonce, 16);
    g_hmac_update(h, body, (gssize)n);
    got = 32;
    g_hmac_get_digest(h, sum, &got);
    g_hmac_unref(h);
    if (memcmp(sum, body + n, TAG))
        return 0;
    uint8_t *out = malloc(n);
    for (size_t i = 0; out && i < n; i++) {
        if (!(i & 31)) {
            const uint32_t at = (uint32_t)(i / 32);
            h = g_hmac_new(G_CHECKSUM_SHA256, key, sizeof key);
            g_hmac_update(h, nonce, 16);
            g_hmac_update(h, (const guchar *)&at, 4);
            got = 32;
            g_hmac_get_digest(h, block, &got);
            g_hmac_unref(h);
        }
        out[i] = body[i] ^ block[i & 31];
    }
    if (out)
        *len = (uint32_t)n;
    return out;
}

/* the container of a .vfx file: the file itself (the marketplace's, one build each), or the x86-64 build of a JSON one */
static uint8_t *container_of(const char *file, size_t size, uint32_t *len)
{
    if (size >= 4 && !memcmp(file, "WVS1", 4))
        return unseal((const uint8_t *)file, size, len);
    if (size < 4 || memcmp(file, "VFX", 4))
        return container(file, len);
    uint8_t *out = malloc(size);
    if (out) {
        memcpy(out, file, size);
        *len = (uint32_t)size;
    }
    return out;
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
    uint32_t id = tried = desktop_vfx_id(menu, e->info.id);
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

const char *desktop_vfx_try(const char *text, size_t size, uint32_t *id)
{
    uint32_t len = 0;
    uint8_t *c = container_of(text, size, &len);
    if (!c)
        return "no build for vfx-x86_64";
    if (neffects >= EFFECTS) {
        free(c);
        return "no room for more effects";
    }
    tried = 0;
    const char *why = add(c, len);          /* read into the next place, and taken out again */
    if (!why)
        neffects--;
    memset(&effects[neffects], 0, sizeof effects[0]);
    free(c);
    *id = tried;
    if (tried)                              /* read to the end: only another may have its id */
        why = 0;
    for (int i = 0; !why && i < neffects; i++)
        if (effects[i].desc.id == tried && !effects[i].imported)
            why = "one of the effects already there, not imported, has its id";
    return why;
}

static int is_vfx(const struct dirent *d)
{
    size_t n = strlen(d->d_name);
    return n > 4 && !strcmp(d->d_name + n - 4, ".vfx");
}

void desktop_vfx_clear(void)
{
    for (int i = 0; i < SLOTS; i++)
        for (int k = 0; k < INSTANCES; k++) {
            a64_free(held[i].m[k]);
            held[i].m[k] = 0;
        }
    for (int i = 0; i < neffects; i++)
        free(effects[i].file);
    memset(effects, 0, sizeof effects);
    neffects = 0;
}

static void scan(const char *dir, int imported)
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
            c = container_of(text, got, &len);
        }
        const char *why = c ? add(c, len) : "no build for vfx-x86_64";
        if (!why)
            effects[neffects - 1].imported = (uint8_t)imported;
        if (why) {
            fprintf(stderr, "vfx: %s: %s\n", path, why);
            free(c);
        }
        free(text);
        if (f)
            fclose(f);
    }
    free(list);
}

void desktop_vfx_scan(const char *dir)
{
    char imported[1024];
    scan(dir, 0);
    int own = neffects;                 /* first: an imported one cannot take the place of one of these */
    snprintf(imported, sizeof imported, "%s/imported", dir);
    if (!access(imported, R_OK))
        scan(imported, 1);
    printf("vfx: %d effects from %s, %d of them imported\n", neffects, dir, neffects - own);
}
