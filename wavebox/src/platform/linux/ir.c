/*
 * User IRs, played by the factory's own CAB engine: it reads 2048 int24 samples (scale 2^-23) from where Init says,
 * 1024 of them with Precision 0 (tools/gp150/core/cab.py). Peak normalised to 0.99, as the factory's bank.
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fw/bytes.h"
#include "linux.h"

#define SLOTS    20
#define SAMPLES  2048
#define ENTRY    512
#define META     0x34
#define PARAMS   (META + 0x18)
#define CAB_ID   0x0a100000u            /* the original's id of User IR 1 */

/* word 0 is what Init is given: the engine reads from the next one on */
static struct ir { int32_t word[1 + SAMPLES]; char name[17]; uint8_t slot, entry[ENTRY]; } irs[SLOTS];
static int count;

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

/* PCM 16/24/32 or float32 -> the slot; 0 = not a WAV of 48 kHz with sound in it */
static int read_wav(const char *path, int32_t *out, int normalise)
{
    static uint8_t file[1 << 20];
    static float x[SAMPLES];
    FILE *f = fopen(path, "rb");
    size_t len = f ? fread(file, 1, sizeof file, f) : 0;
    if (f)
        fclose(f);
    if (len < 44 || memcmp(file, "RIFF", 4) || memcmp(file + 8, "WAVE", 4))
        return 0;
    const uint8_t *data = 0;
    size_t size = 0;
    unsigned tag = 0, channels = 0, rate = 0, bits = 0;
    for (size_t at = 12; at + 8 <= len;) {
        size_t n = rd32(file + at + 4);
        const uint8_t *body = file + at + 8;
        size_t have = n < len - at - 8 ? n : len - at - 8;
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
    unsigned step = channels * bits / 8;
    if (!data || !step || rate != 48000 || !((tag == 1 && (bits == 16 || bits == 24 || bits == 32)) ||
                                               (tag == 3 && bits == 32)))
        return 0;
    int n = 0;
    float peak = 0.0f;
    for (; n < SAMPLES && (size_t)(n + 1) * step <= size; n++) {
        const uint8_t *p = data + (size_t)n * step;
        if (tag == 3)
            memcpy(&x[n], p, 4);
        else if (bits == 16)
            x[n] = (float)(int16_t)rd16(p) / 32768.0f;
        else if (bits == 24)
            x[n] = (float)((int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8) / 8388608.0f;
        else
            x[n] = (float)(int32_t)rd32(p) / 2147483648.0f;
        float a = x[n] < 0 ? -x[n] : x[n];
        if (a > peak)
            peak = a;
    }
    if (!(peak > 1e-6f && peak < 1e6f))
        return 0;
    for (int i = 0; i < SAMPLES; i++)           /* past the end: as an erased slot */
        out[i] = i < n ? (int32_t)(normalise ? x[i] / peak * 0.99f * 8388607.0f : x[i] * 8388608.0f) : -1;
    return 1;
}

#ifdef WAVEOD_A64
/* The factory's cabinets (tools/gp150/core/cab.py: section e of the firmware), for wavebox: DIR/factory with the WAVs and
   cabs.tsv (number, id, name, category, file). Cabinet k of the list is number k + 1, which is how the presets name it,
   so it is all of them or none. Their samples are kept as they are. */
#define FACTORY 35
static struct { int32_t word[SAMPLES]; char name[17]; uint32_t id; } fab[FACTORY];
static int nfab;

static void factory_scan(const char *dir)
{
    char path[768], line[256];
    snprintf(path, sizeof path, "%s/factory/cabs.tsv", dir);
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    int n = 0;
    while (n < FACTORY && fgets(line, sizeof line, f)) {
        char *save, *number = strtok_r(line, "\t\r\n", &save);
        if (!number || *number == '#')
            continue;
        char *id = strtok_r(0, "\t\r\n", &save), *name = strtok_r(0, "\t\r\n", &save);
        char *category = strtok_r(0, "\t\r\n", &save), *file = strtok_r(0, "\t\r\n", &save);
        if (!category || atoi(number) != n + 1)
            break;
        if (!file)                      /* no category (the acoustics): the file is in its place */
            file = category;
        snprintf(path, sizeof path, "%s/factory/%s", dir, file);
        if (!read_wav(path, fab[n].word, 0))
            break;
        fab[n].id = (uint32_t)strtoul(id, 0, 16);
        snprintf(fab[n].name, sizeof fab[n].name, "%s", name);
        n++;
    }
    fclose(f);
    nfab = n == FACTORY ? n : 0;
    if (nfab)
        printf("IR: %d factory cabinets\n", nfab);
    else
        printf("IR: factory cabinets left out: number %d of %s/factory did not load\n", n + 1, dir);
}

int ir_factory_count(void) { return nfab; }
const char *ir_factory_name(int i) { return fab[i].name; }
uint32_t ir_factory_id(int i) { return fab[i].id; }
const int32_t *ir_factory_samples(int i) { return fab[i].word; }
#endif

static int by_slot(const void *a, const void *b) { return ((const struct ir *)a)->slot - ((const struct ir *)b)->slot; }

void ir_scan(const char *dir)
{
#ifdef WAVEOD_A64
    factory_scan(dir);
#endif
    DIR *d = opendir(dir);
    if (!d) {
        perror(dir);
        return;
    }
    for (struct dirent *f; count < SLOTS && (f = readdir(d));) {
        size_t len = strlen(f->d_name);
        char *end;
        long slot = strtol(f->d_name, &end, 10);
        if (len < 5 || strcmp(f->d_name + len - 4, ".wav"))
            continue;
        int taken = 0;
        for (int i = 0; i < count; i++)
            taken |= irs[i].slot == slot;
        char path[768];
        snprintf(path, sizeof path, "%s/%s", dir, f->d_name);
        if (slot < 1 || slot > SLOTS || *end != '-' || taken || !read_wav(path, irs[count].word + 1, 1)) {
            printf("IR: %s left out (NN-name.wav, NN 1..20 once, PCM or float, 48 kHz)\n", f->d_name);
            continue;
        }
        irs[count].slot = (uint8_t)slot;
        snprintf(irs[count].name, sizeof irs[0].name, "%.*s", (int)(f->d_name + len - 4 - (end + 1)), end + 1);
        printf("IR: %ld %s\n", slot, irs[count].name);
        count++;
    }
    closedir(d);
    qsort(irs, (size_t)count, sizeof irs[0], by_slot);
}

static uint32_t text(uint8_t *e, uint32_t *at, const char *s)
{
    uint32_t start = *at;
    while (*s && *at < ENTRY - 1)
        e[(*at)++] = (uint8_t)*s++;
    e[(*at)++] = 0;
    return start;
}

void ir_describe(const uint8_t *cab)
{
    uint32_t n = rd16(cab + META + 0x12);
    const uint8_t *params = cab + rd32(cab + META + 0x14);
    if (n > 8)
        n = 8;
    for (int i = 0; i < count; i++) {
        uint8_t *e = irs[i].entry;
        uint32_t at = PARAMS + 24 * n;
        memset(e, 0, ENTRY);
        put32(e + 4, ENTRY);
        put32(e + 0x24, 0xffaa55aau);
        put32(e + META, CAB_ID + irs[i].slot - 1u);
        put32(e + META + 4, text(e, &at, irs[i].name));
        put32(e + META + 8, text(e, &at, "User IR"));
        put32(e + META + 0x0c, 0xffffffffu);
        put16(e + META + 0x10, rd16(cab + META + 0x10));
        put16(e + META + 0x12, n);
        put32(e + META + 0x14, PARAMS);
        for (uint32_t k = 0; k < n; k++) {
            memcpy(e + PARAMS + 24 * k, params + 24 * k, 24);
            put32(e + PARAMS + 24 * k, text(e, &at, (const char *)cab + rd32(params + 24 * k)));
        }
    }
}

int ir_count(void) { return count; }
const uint8_t *ir_entry(int i) { return i >= 0 && i < count ? irs[i].entry : 0; }
const char *ir_name(int i) { return irs[i].name; }
int ir_slot(int i) { return irs[i].slot; }
uint32_t ir_word(int i) { return (uint32_t)(uintptr_t)irs[i].word; }
const int32_t *ir_samples(int i) { return irs[i].word + 1; }    /* TAPS int24 samples (scale 2^-23), -1 past the end */
