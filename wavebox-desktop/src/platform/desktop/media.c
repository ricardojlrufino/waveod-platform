/* See media.h. */
#define _GNU_SOURCE
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "desktop.h"
#include "fw/bytes.h"
#include "fw/crc32.h"
#include "fw/ir_store.h"
#include "fw/library.h"
#include "json.h"
#include "media.h"
#include "nam/capture.h"
#include "platform/audio.h"
#include "sdk/wvfx.h"

#define ITEMS       512             /* of a menu */
#define DEPTH       3               /* folders inside folders */
#define BLOB        0x2000u         /* the most an item's data takes: a capture, or 2048 samples */
#define FILE_MAX    (32u << 20)
#define FADE        64

static struct item {
    uint32_t id;
    char name[24];
    uint8_t *data;
} items[MEDIA_KINDS][ITEMS];
static int count[MEDIA_KINDS], skipped[MEDIA_KINDS];

static int kind_of(int menu) { return menu == MENU_CAB ? MEDIA_CAB : menu == MENU_IR ? MEDIA_IR : menu == MENU_CLONE ? MEDIA_NAM : -1; }

int ext_media_count(int menu) { int k = kind_of(menu); return k < 0 ? 0 : count[k]; }
int media_skipped(enum media_kind kind) { return skipped[kind]; }

int ext_media_item(int menu, int i, uint32_t *id, char *name, unsigned size)
{
    int k = kind_of(menu);
    if (k < 0 || i < 0 || i >= count[k])
        return -1;
    if (id)
        *id = items[k][i].id;
    if (name)
        snprintf(name, size, "%s", items[k][i].name);
    return 0;
}

uint32_t ext_media_offset(int menu, int i)
{
    int k = kind_of(menu);
    return k < 0 || i < 0 || i >= count[k] ? 0 : MEDIA_BASE + (uint32_t)(k * ITEMS + i) * MEDIA_STEP;
}

const uint8_t *media_ptr(uint32_t offset, uint32_t len)
{
    uint32_t n = (offset - MEDIA_BASE) / MEDIA_STEP, at = (offset - MEDIA_BASE) % MEDIA_STEP;
    uint32_t k = n / ITEMS, i = n % ITEMS;
    return k < MEDIA_KINDS && i < (uint32_t)count[k] && at <= BLOB && len <= BLOB - at ? items[k][i].data + at : 0;
}

/* ---------------------------------------------------------------- the folders */

struct file { char path[1024]; size_t from; };      /* from: where the part inside the folder starts */

static int ends(const char *name, const char *ext)
{
    size_t n = strlen(name), e = strlen(ext);
    return n > e && !strcasecmp(name + n - e, ext);
}

static int files_in(const char *dir, size_t from, const char *ext, struct file *out, int n, int max, int depth)
{
    struct dirent **list;
    int found = scandir(dir, &list, 0, alphasort);
    for (int i = 0; i < found; i++) {
        const char *name = list[i]->d_name;
        char path[1024];
        struct stat st;
        if (name[0] != '.' && snprintf(path, sizeof path, "%s/%s", dir, name) < (int)sizeof path && !stat(path, &st)) {
            if (S_ISDIR(st.st_mode) && depth < DEPTH)
                n = files_in(path, from, ext, out, n, max, depth + 1);
            else if (S_ISREG(st.st_mode) && ends(name, ext) && n < max) {
                memcpy(out[n].path, path, sizeof path);
                out[n++].from = from;
            }
        }
        free(list[i]);
    }
    if (found >= 0)
        free(list);
    return n;
}

uint32_t media_signature(uint32_t h, const char *dir, const char *ext)
{
    static struct file list[ITEMS * 2];
    int n = dir[0] ? files_in(dir, strlen(dir) + 1, ext, list, 0, ITEMS * 2, 0) : 0;
    h = crc32(h, (const uint8_t *)dir, (uint32_t)strlen(dir) + 1);
    for (int i = 0; i < n; i++) {
        struct stat st;
        if (stat(list[i].path, &st))
            continue;
        uint64_t what[3] = { (uint64_t)st.st_size, (uint64_t)st.st_mtim.tv_sec, (uint64_t)st.st_mtim.tv_nsec };
        h = crc32(crc32(h, (const uint8_t *)list[i].path, (uint32_t)strlen(list[i].path) + 1), (const uint8_t *)what, sizeof what);
    }
    return h;
}

/* the whole file and a 0 after it, or 0; the caller frees it */
static uint8_t *read_all(const char *path, size_t *len)
{
    struct stat st;
    FILE *f = fopen(path, "rb");
    uint8_t *d = 0;
    if (f && !fstat(fileno(f), &st) && st.st_size > 0 && st.st_size <= (off_t)FILE_MAX &&
        (d = malloc((size_t)st.st_size + 1)) && fread(d, 1, (size_t)st.st_size, f) == (size_t)st.st_size) {
        d[st.st_size] = 0;
        *len = (size_t)st.st_size;
    } else {
        free(d);
        d = 0;
    }
    if (f)
        fclose(f);
    return d;
}

/* ---------------------------------------------------------------- impulse responses */

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24);
}

/* sample i of the first channel */
static float sample(const uint8_t *data, unsigned tag, unsigned bits, unsigned frame, size_t i)
{
    const uint8_t *p = data + i * frame;
    float x;
    if (tag == 3) {
        memcpy(&x, p, 4);
        return isfinite(x) ? x : 0.0f;
    }
    uint32_t v = bits == 16 ? (uint32_t)(p[0] | p[1] << 8) << 16
               : bits == 24 ? (uint32_t)(p[0] | p[1] << 8 | p[2] << 16) << 8 : rd32(p);
    return (float)(int32_t)v / 2147483648.0f;
}

/* a .wav -> IR_SAMPLES int24 at the engine's rate (windowed sinc when the file's differs); 0 = not one */
static int load_ir(const char *path, uint8_t *out)
{
    size_t len = 0;
    uint8_t *file = read_all(path, &len);
    const uint8_t *data = 0;
    size_t size = 0;
    unsigned tag = 0, channels = 0, rate = 0, bits = 0;
    if (!file || len < 44 || memcmp(file, "RIFF", 4) || memcmp(file + 8, "WAVE", 4))
        goto bad;
    for (size_t at = 12; at + 8 <= len;) {
        size_t n = rd32(file + at + 4), have = n < len - at - 8 ? n : len - at - 8;
        const uint8_t *body = file + at + 8;
        if (!memcmp(file + at, "fmt ", 4) && have >= 16) {
            tag = rd16(body), channels = rd16(body + 2), rate = rd32(body + 4), bits = rd16(body + 14);
            if (tag == 0xfffe && have >= 26)            /* extensible: the real tag */
                tag = rd16(body + 24);
        } else if (!memcmp(file + at, "data", 4)) {
            data = body;
            size = have;
        }
        at += 8 + n + (n & 1);
    }
    unsigned frame = channels * (bits / 8);
    if (!data || rate < 8000 || rate > 384000 || !frame || size < frame ||
        !((tag == 1 && (bits == 16 || bits == 24 || bits == 32)) || (tag == 3 && bits == 32)))
        goto bad;
    size_t frames = size / frame;
    double ratio = (double)rate / AUDIO_RATE, cut = (ratio > 1 ? 1 / ratio : 1.0) * 0.97, half = 32 / cut;
    size_t total = (size_t)((double)frames / ratio);
    for (int i = 0; i < IR_SAMPLES; i++) {
        double x = 0;
        if (rate == (unsigned)AUDIO_RATE) {
            x = (size_t)i < frames ? sample(data, tag, bits, frame, (size_t)i) : 0.0;
        } else if ((size_t)i < total) {
            double t = i * ratio;
            long lo = (long)ceil(t - half), hi = (long)(t + half);
            for (long k = lo < 0 ? 0 : lo; k <= hi && k < (long)frames; k++) {
                double d = (double)k - t, u = d / half;
                if (fabs(u) >= 1)
                    continue;
                double w = 0.42 + 0.5 * cos(M_PI * u) + 0.08 * cos(2 * M_PI * u);
                x += sample(data, tag, bits, frame, (size_t)k) * w * (d == 0 ? cut : sin(M_PI * cut * d) / (M_PI * d));
            }
        }
        if (total > (size_t)IR_SAMPLES && i >= IR_SAMPLES - FADE)       /* cut short: the end faded out */
            x *= 0.5 + 0.5 * cos(M_PI * (i - (IR_SAMPLES - FADE) + 1) / FADE);
        x *= 8388608.0;
        put32(out + 4 * i, (uint32_t)(int32_t)(x > 8388607.0 ? 8388607.0 : x < -8388608.0 ? -8388608.0 : x));
    }
    free(file);
    return 1;
bad:
    free(file);
    return 0;
}

/* ---------------------------------------------------------------- NAM captures */

#define C       3
#define HEAD_K  16
#define LAYERS  23

/* the model object if it is an A2-Lite network, with its weights read into w */
static int lite(const char *m, float *w)
{
    const char *arch = json_member(m, "architecture"), *p = json_member(m, "weights");
    const char *config = json_member(m, "config"), *layer = config ? json_item(json_member(config, "layers"), 0) : 0;
    const char *channels = layer ? json_member(layer, "channels") : 0;
    if (!arch || strncmp(arch, "\"WaveNet\"", 9) || !p || *p != '[' || !channels || atoi(channels) != C)
        return 0;
    int n = 0;
    for (p = json_space(p + 1); *p && *p != ']'; p = json_space(p)) {
        char *end;
        float v = strtof(p, &end);
        if (end == p || n >= A2_NUM_WEIGHTS)
            return 0;
        w[n++] = v;
        p = json_space(end);
        if (*p == ',')
            p++;
    }
    return n == A2_NUM_WEIGHTS;
}

/* the .nam's weights in the engine's order (every per-tap matrix column-major), as wavebox-web/src/proto/media.ts */
static int pack(const float *w, float *out)
{
    int at = 0, n = 0;
#define TAKE(k) for (int t = 0; t < (k); t++) out[n++] = w[at++]
    TAKE(C);
    for (int l = 0; l < LAYERS; l++) {
        const int K = l == 14 || l == 15 ? 15 : 6;
        for (int i = 0; i < C; i++)
            for (int j = 0; j < C; j++)
                for (int k = 0; k < K; k++)
                    out[n + k * 9 + j * C + i] = w[at++];
        n += K * 9;
        TAKE(C);
        TAKE(C);
        for (int i = 0; i < C; i++)
            for (int j = 0; j < C; j++)
                out[n + j * C + i] = w[at++];
        n += 9;
        TAKE(C);
    }
    for (int j = 0; j < C; j++)
        for (int k = 0; k < HEAD_K; k++)
            out[n + k * C + j] = w[at++];
    n += HEAD_K * C;
    TAKE(2);
#undef TAKE
    return at == A2_NUM_WEIGHTS && n == A2_NUM_WEIGHTS;
}

static int load_nam(const char *path, uint8_t *out)
{
    _Static_assert(NAM_CAPTURE_BYTES <= BLOB, "a capture fits");
    static float w[A2_NUM_WEIGHTS], packed[A2_NUM_WEIGHTS];
    size_t len = 0;
    char *text = (char *)read_all(path, &len);
    if (!text)
        return 0;
    const char *model = lite(text, w) ? text : 0;
    const char *config = model ? 0 : json_member(text, "config");
    const char *subs = config ? json_member(config, "submodels") : 0, *sub;
    for (int i = 0; !model && (sub = json_item(subs, i)); i++) {       /* a container of several sizes */
        const char *m = json_member(sub, "model");
        if (m && lite(m, w))
            model = m;
    }
    int ok = model && pack(w, packed);
    if (ok) {
        const char *meta = json_member(text, "metadata"), *loud = meta ? json_member(meta, "loudness") : 0;
        const char *rate = json_member(model, "sample_rate");
        if (!rate)
            rate = json_member(text, "sample_rate");
        struct nam_capture h = { NAM_CAPTURE_MAGIC, NAM_CAPTURE_VERSION, A2_NUM_WEIGHTS, -18.0f, 48000.0f, 0, 0, { 0 } };
        if (loud && *loud != 'n')
            h.loudness = strtof(loud, 0);
        if (rate && *rate != 'n')
            h.sample_rate = strtof(rate, 0);
        h.crc = crc32(0, (const uint8_t *)packed, sizeof packed);
        memcpy(out, &h, sizeof h);
        memcpy(out + NAM_CAPTURE_HEADER, packed, sizeof packed);
    }
    free(text);
    return ok;
}

/* ---------------------------------------------------------------- the scan */

/* the file's name without its extension */
static void stem(const char *path, char *out, size_t size)
{
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    const char *dot = strrchr(base, '.');
    snprintf(out, size, "%.*s", (int)(dot && dot > base ? dot - base : (long)strlen(base)), base);
}

/* A cabinets' folder may list its files ("number, id, name, category, file", tab-separated, *.tsv): then the id and the
   name come from the list, so that a GP-150 preset finds its cabinet */
static void listed(const char *dir, const char *file, uint32_t *id, char *name, size_t size)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        char path[1300], line[600];
        if (!ends(e->d_name, ".tsv"))
            continue;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        FILE *f = fopen(path, "r");
        while (f && fgets(line, sizeof line, f)) {
            char *field[5], *p = line;
            int k = 0;
            line[strcspn(line, "\r\n")] = 0;
            while (k < 5 && p) {
                field[k++] = p;
                if ((p = strchr(p, '\t')))
                    *p++ = 0;
            }
            if (line[0] != '#' && k == 5 && !strcmp(field[4], file)) {
                *id = (uint32_t)strtoul(field[1], 0, 16);
                snprintf(name, size, "%s", field[2]);
            }
        }
        if (f)
            fclose(f);
    }
    if (d)
        closedir(d);
}

static void scan(enum media_kind kind, int menu, const char *dir, const char *ext, int (*load)(const char *, uint8_t *))
{
    static struct file list[ITEMS];
    int n = dir[0] ? files_in(dir, strlen(dir) + 1, ext, list, 0, ITEMS, 0) : 0;
    for (int i = 0; i < n; i++) {
        struct item *it = &items[kind][count[kind]];
        it->data = calloc(1, BLOB);
        if (!it->data || !load(list[i].path, it->data)) {
            fprintf(stderr, "media: %s: %s\n", list[i].path,
                    kind == MEDIA_NAM ? "not a .nam with an A2-Lite network" : "not a WAV this reads");
            free(it->data);
            skipped[kind]++;
            continue;
        }
        const char *inside = list[i].path + list[i].from;
        uint32_t id = WVFX_ID(menu, crc32(0, (const uint8_t *)inside, (uint32_t)strlen(inside)));    /* the file's, so a preset finds it */
        for (int j = 0; j < count[kind]; j++)
            if (items[kind][j].id == id)
                id = WVFX_ID(menu, id + 1), j = -1;
        it->id = id;
        stem(list[i].path, it->name, sizeof it->name);
        if (kind == MEDIA_CAB)
            listed(dir, inside, &it->id, it->name, sizeof it->name);
        count[kind]++;
    }
}

void media_scan(const char *cabs, const char *irs, const char *nam)
{
    for (int k = 0; k < MEDIA_KINDS; k++) {
        for (int i = 0; i < count[k]; i++)
            free(items[k][i].data);
        count[k] = skipped[k] = 0;
    }
    scan(MEDIA_CAB, MENU_CAB, cabs, ".wav", load_ir);
    scan(MEDIA_IR, MENU_IR, irs, ".wav", load_ir);
    scan(MEDIA_NAM, MENU_CLONE, nam, ".nam", load_nam);
}
