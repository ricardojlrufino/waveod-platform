/*
 * One factory effect of the GP-150 at a time, from the effect library in flash (update section d, 0x60800000),
 * loaded as the V1.1.1 app loads it: the code to the ITCM address it was linked for, the rest of the entry to
 * the SDRAM window of its menu, then Init. Each menu has fixed windows (the app's table at OCRAM 0x20258098),
 * which the linker script leaves free. Format: fx-studio devices/fx-valeton-gp150/docs/formato.md.
 *
 * The bootloader's flash configuration block declares 8 MB to the FlexSPI controller and the library starts at
 * 8 MB: a read there is a bus fault until the size is set to the 16 MB of the chip, as the original does.
 */
#include "board/gp150/board.h"
#include "engine/module_call.h"
#include "ui/gp150/gp_app.h"

#define LIBRARY     0x60800000u
#define FLEXSPI_MCR0    0x402a8000u
#define FLEXSPI_A1CR0   0x402a8060u         /* flash size in KB */
#define FLEXSPI_STS0    0x402a80e0u
#define MAGIC       0xffaa55aau
#define FPSCR_APP   0x03000000u         /* flush to zero and default NaN, as the original */
#define FPDSCR      0xe000ef3cu
#define DWT_CYCCNT  0xe0001004u
#define BLOCK_CYCLES (600000000u / 48000u * FX_FRAMES)
#define W32(a)      (*(volatile uint32_t *)(uintptr_t)(a))

struct window { uint32_t code, code_cap, iram, iram_size, sram, sram_size; };

static const struct window win_dst = { 0x00044200, 0x5400, 0x20216800, 0x00c00, 0x81656400, 0x002800 };
static const struct window win_mod = { 0x0006de00, 0x4000, 0x20248c00, 0x0e400, 0x8168f400, 0x05f000 };
static const struct window win_dly = { 0x00071e00, 0x3000, 0x20257000, 0x00c00, 0x816ee400, 0x409c00 };
static const struct window win_rvb = { 0x00074e00, 0x3000, 0x20257c00, 0x00400, 0x81af8000, 0x096000 };

static const struct { uint8_t menu; uint32_t id; const char *tab; const struct window *w; } list[FX_COUNT] = {
    { 2,  0x03000000, "DRV", &win_dst },        /* Green OD */
    { 8,  0x04000001, "MOD", &win_mod },        /* G-Chorus */
    { 9,  0x0b000000, "DLY", &win_dly },        /* Pure */
    { 10, 0x0c000001, "RVB", &win_rvb },        /* Hall */
};

static float knobs[15];                         /* the loaded module reads these */
static float values[FX_COUNT][15];              /* each effect's settings, kept while another is loaded */
static const uint8_t *entries[FX_COUNT];        /* in flash, 0 = the library does not hold it */
static uint32_t beat_ms[4] = { 500 };           /* Init's second argument and Process's beat: 120 BPM */
static float *extra[4];
static uint8_t enabled = 1;
static uint32_t process_at;
static const uint8_t *shown[FX_COUNT][GP_PARAMS_MAX];     /* parameter records on the screen */
static int nshown[FX_COUNT];
static int current = -1;
static volatile uint32_t ready, peak;

static void words_zero(uint32_t at, uint32_t size)
{
    for (volatile uint32_t *p = (volatile uint32_t *)(uintptr_t)at, *end = p + size / 4; p < end; p++)
        *p = 0;
}

static void bytes_copy(uint32_t to, const uint8_t *from, uint32_t n)
{
    volatile uint8_t *p = (volatile uint8_t *)(uintptr_t)to;
    while (n--)
        *p++ = *from++;
}

static const uint8_t *find_entry(int menu, uint32_t id)
{
    const uint8_t *lib = (const uint8_t *)(uintptr_t)LIBRARY;
    const uint32_t *head = (const uint32_t *)lib;
    if ((uint32_t)menu >= head[5])
        return 0;
    const uint32_t *l = (const uint32_t *)(lib + head[6 + menu]);
    for (uint32_t i = 0; i < l[0] && i < 256; i++) {
        const uint32_t *e = (const uint32_t *)(lib + l[1 + i]);
        if (e[9] == MAGIC && e[13] == id)               /* +0x24 magic, +0x34 preset id */
            return (const uint8_t *)e;
    }
    return 0;
}

/* the code runs from RAM: nothing reads the flash while the controller is changed */
static void flash_whole_chip(void)
{
    __asm volatile("dsb");
    while ((W32(FLEXSPI_STS0) & 3u) != 3u) {}   /* sequence and arbiter idle */
    W32(FLEXSPI_A1CR0) = 0x4000u;
    W32(FLEXSPI_MCR0) |= 1u;                    /* software reset: empties the read buffers, keeps the set-up */
    while (W32(FLEXSPI_MCR0) & 1u) {}
    __asm volatile("dsb\n isb");
}

static void defaults(int i)
{
    const uint8_t *entry = find_entry(list[i].menu, list[i].id);
    entries[i] = entry;
    if (!entry)
        return;
    const uint8_t *meta = entry + 0x34;
    uint32_t nparams = *(const uint16_t *)(meta + 0x12), at = ((const uint32_t *)meta)[5];
    for (uint32_t k = 0; k < nparams && k < 15; k++) {
        const uint8_t *p = entry + at + 24 * k;
        if (p[20] >= 15)
            continue;
        values[i][p[20]] = *(const float *)(p + 16);
        if (p[22] >> 4 != 2 && nshown[i] < GP_PARAMS_MAX)   /* not Sync: its divisions are not known yet */
            shown[i][nshown[i]++] = p;
    }
}

void fx_setup(void)
{
    flash_whole_chip();
    for (int i = 0; i < FX_COUNT; i++)
        defaults(i);
    W32(FPDSCR) = FPSCR_APP;                    /* for the FP context of the audio interrupt */
    __asm volatile("vmsr fpscr, %0" :: "r"(FPSCR_APP));
}

/* returns the effect's name, 0 when the library does not hold it (audio then goes through dry) */
const char *fx_load(int i)
{
    ready = 0;
    current = i;
    __asm volatile("dsb");
    const struct window *w = list[i].w;
    const uint8_t *entry = entries[i];
    if (!entry)
        return 0;
    const uint32_t *e = (const uint32_t *)entry;
    uint32_t total = e[1], code_off = e[2], code_size = e[3], init = e[7], process = e[8];
    uint32_t const_size = total - code_off - code_size;
    if (code_size > w->code_cap || const_size > w->sram_size || init - w->code >= code_size ||
        process - w->code >= code_size)
        return 0;

    words_zero(w->iram, w->iram_size);
    words_zero(w->sram, w->sram_size);
    bytes_copy(w->code, entry + code_off, code_size);
    bytes_copy(w->sram, entry + code_off + code_size, const_size);
    __asm volatile("dsb\n isb");

    const uint32_t *m = (const uint32_t *)(entry + 0x34);
    for (int k = 0; k < 15; k++)
        knobs[k] = values[i][k];
    module_call_init(init, knobs, beat_ms);
    process_at = process;
    peak = 0;
    __asm volatile("dsb");
    ready = 1;
    return (const char *)(entry + m[1]);
}

const char *gp_fx_tab(int i) { return list[i].tab; }

const char *gp_fx_name(int i)
{
    return entries[i] ? (const char *)(entries[i] + ((const uint32_t *)(entries[i] + 0x34))[1]) : "Sem efeito";
}

int gp_fx_params(int i) { return nshown[i]; }

/* record: name offset, min, max, step, default, then the index in knobs */
void gp_fx_param(int i, int k, struct gp_param *out)
{
    const uint8_t *record = shown[i][k];
    const uint32_t *r = (const uint32_t *)record;
    const float *f = (const float *)record;
    out->name = (const char *)(entries[i] + r[0]);
    out->min = f[1];
    out->max = f[2];
    out->step = f[3];
    out->value = values[i][record[20]];
}

int gp_fx_turn(int i, int k, int steps)
{
    struct gp_param p;
    if (k >= nshown[i] || !steps)
        return 0;
    gp_fx_param(i, k, &p);
    int top = (int)((p.max - p.min) / p.step + 0.5f);
    int at = (int)((p.value - p.min) / p.step + 0.5f) + steps;
    at = at < 0 ? 0 : at > top ? top : at;
    float value = at == top ? p.max : p.min + (float)at * p.step;
    int idx = shown[i][k][20];
    values[i][idx] = value;
    if (i == current)
        knobs[idx] = value;
    return value != p.value;
}

void fx_enable(int on) { enabled = on ? 1 : 0; }

/* in the audio interrupt: FX_FRAMES stereo frames, in place; aux holds the same input */
void fx_process(float *io, float *aux)
{
    if (!ready)
        return;
    uint32_t t = W32(DWT_CYCCNT);
    module_call_process(process_at, io, FX_FRAMES, knobs, aux, &enabled, beat_ms, extra);
    t = W32(DWT_CYCCNT) - t;
    if (t > peak)
        peak = t;
}

/* worst block since the last call, percent of the block time */
uint32_t fx_load_percent(void)
{
    uint32_t p = peak;
    peak = 0;
    return p / (BLOCK_CYCLES / 100u);
}
