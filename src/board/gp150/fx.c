/*
 * Factory effects of the GP-150 in series, from the effect library in flash (update section d, 0x60800000): one
 * model for each of the original's 12 menus, each loaded as the V1.1.1 app loads it - the code to the ITCM address
 * it was linked for, the rest of the entry to the SDRAM window of its menu, then Init. The windows are the app's
 * table at OCRAM 0x20258098, which the linker script leaves free. Format: fx-studio
 * devices/fx-valeton-gp150/docs/formato.md.
 *
 * CAB: one module (CAB IR) whose Init takes a pointer to the response, in the cabinet bank (section e,
 * 0x609c0000); the cabinets are its models. NS ClONE is not loaded: it needs a capture.
 *
 * The bootloader's flash configuration block declares 8 MB to the FlexSPI controller and the library starts at
 * 8 MB: a read there is a bus fault until the size is set to the 16 MB of the chip, as the original does.
 */
#include "board/gp150/board.h"
#include "platform/safety.h"
#include "engine/module_call.h"
#include "ui/gp150/gp_app.h"

#define LIBRARY     0x60800000u
#define CABS        0x609c0000u         /* records of 0x48 bytes from 0x58, responses of 0x2000 from 0x1000 */
#define CAB_MAX     40
#define MENU_NS     3
#define MENU_CAB    6
#define MODEL_MAX   64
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

static const struct window window[GP_BLOCKS] = {
    { 0x0003e200, 0x04000, 0x20204000, 0x0e400, 0x81600000, 0x056400 },     /* PRE */
    { 0x00042200, 0x02000, 0x20212400, 0x04400, 0x81656400, 0x000000 },     /* WAH */
    { 0x00044200, 0x05400, 0x20216800, 0x00c00, 0x81656400, 0x002800 },     /* DST */
    { 0x00049600, 0x18000, 0x20217400, 0x1b000, 0x81658c00, 0x014000 },     /* NS */
    { 0x00061600, 0x05400, 0x20232400, 0x00800, 0x8166cc00, 0x002800 },     /* AMP */
    { 0x00066a00, 0x01800, 0x20232c00, 0x04400, 0x8166f400, 0x002800 },     /* NR */
    { 0x00068200, 0x03400, 0x20237000, 0x11800, 0x81671c00, 0x01d800 },     /* CAB */
    { 0x0006b600, 0x02800, 0x20248800, 0x00400, 0x8168f400, 0x000000 },     /* EQ */
    { 0x0006de00, 0x04000, 0x20248c00, 0x0e400, 0x8168f400, 0x05f000 },     /* MOD */
    { 0x00071e00, 0x03000, 0x20257000, 0x00c00, 0x816ee400, 0x409c00 },     /* DLY */
    { 0x00074e00, 0x03000, 0x20257c00, 0x00400, 0x81af8000, 0x096000 },     /* RVB */
    { 0x00077e00, 0x00200, 0x20258000, 0x00000, 0x81b8e000, 0x000000 },     /* VOL */
};

/* the model a menu starts with, by preset id; 0 = its first */
static const uint32_t first_id[GP_BLOCKS] = { [2] = 0x03000000, [8] = 0x04000001,     /* Green OD, G-Chorus, */
                                              [9] = 0x0b000000, [10] = 0x0c000001 };  /* Pure, Hall */

static const uint8_t *models[GP_BLOCKS][MODEL_MAX];    /* the entries in flash, the menu's "None" left out */
static uint8_t nmodels[GP_BLOCKS], model[GP_BLOCKS];
static char cab_name[CAB_MAX][17];
static uint32_t cab_word;                       /* CAB IR's Init: the response is in the words after this address */

static float knobs[GP_BLOCKS][15];              /* each module reads its own */
static uint32_t beat_ms[GP_BLOCKS][4];          /* Init's second argument and Process's beat */
static float *extra[GP_BLOCKS][4];
static uint32_t tempo_ms = 500;                  /* a beat: 120 BPM */
static uint8_t enabled[GP_BLOCKS];
static uint32_t process_at[GP_BLOCKS];          /* 0 = not loaded: the audio passes it by */
static const uint8_t *shown[GP_BLOCKS][GP_PARAMS_MAX];    /* parameter records on the screen */
static uint8_t nshown[GP_BLOCKS];
static volatile uint8_t order[GP_BLOCKS], norder;
static volatile uint32_t peak;
static volatile uint8_t no_cab;                 /* bit 0 = output L, bit 1 = R without the cabinet */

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

static int same(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

/* meta, at entry + 0x34: preset id, name, category, link, u16 cost, u16 parameters, their offset */
static const char *entry_text(const uint8_t *entry, int field)
{
    return (const char *)(entry + ((const uint32_t *)(entry + 0x34))[field]);
}

static void find_models(int menu)
{
    const uint8_t *lib = (const uint8_t *)(uintptr_t)LIBRARY;
    const uint32_t *head = (const uint32_t *)lib;
    if ((uint32_t)menu >= head[5] || menu == MENU_NS)
        return;
    const uint32_t *l = (const uint32_t *)(lib + head[6 + menu]);
    for (uint32_t i = 0; i < l[0] && i < 256 && nmodels[menu] < MODEL_MAX; i++) {
        const uint32_t *e = (const uint32_t *)(lib + l[1 + i]);
        const uint8_t *entry = (const uint8_t *)e;
        if (e[9] != MAGIC || same(entry_text(entry, 2), "None"))     /* +0x24 magic */
            continue;
        int at = nmodels[menu];                 /* after the last of its type: the lists go type by type */
        for (int k = nmodels[menu] - 1; k >= 0; k--)
            if (same(entry_text(models[menu][k], 2), entry_text(entry, 2))) {
                at = k + 1;
                break;
            }
        for (int k = nmodels[menu]; k > at; k--)
            models[menu][k] = models[menu][k - 1];
        models[menu][at] = entry;
        nmodels[menu]++;
    }
    for (int k = 0; k < nmodels[menu]; k++)
        if (first_id[menu] && *(const uint32_t *)(models[menu][k] + 0x34) == first_id[menu])
            model[menu] = (uint8_t)k;
}

/* the factory cabinets: record k (from 1) has response k; the list ends at the user's own IRs */
static void find_cabs(void)
{
    if (!nmodels[MENU_CAB])
        return;
    int n = 0;
    for (; n < CAB_MAX; n++) {
        const uint8_t *r = (const uint8_t *)(uintptr_t)(CABS + 0x58u + 0x48u * (uint32_t)n);
        const char *name = (const char *)(r + 8);
        if ((uint32_t)(r[0] | r[1] << 8) != (uint32_t)n + 1 || !name[0] ||
            (name[0] == 'U' && name[1] == 's' && name[2] == 'e' && name[3] == 'r'))
            break;
        for (int i = 0; i < 16; i++)
            cab_name[n][i] = name[i];
    }
    nmodels[MENU_CAB] = (uint8_t)n;
}

static const uint8_t *entry_of(int b, int i) { return models[b][b == MENU_CAB ? 0 : i]; }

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

/* the model's parameter records, and its default values */
static void defaults(int b)
{
    const uint8_t *entry = entry_of(b, model[b]);
    const uint8_t *meta = entry + 0x34;
    uint32_t nparams = *(const uint16_t *)(meta + 0x12), at = ((const uint32_t *)meta)[5];
    nshown[b] = 0;
    for (int i = 0; i < 15; i++)
        knobs[b][i] = 0.0f;
    for (uint32_t k = 0; k < nparams && k < 15; k++) {
        const uint8_t *p = entry + at + 24 * k;
        if (p[20] >= 15)
            continue;
        knobs[b][p[20]] = *(const float *)(p + 16);
        if (nshown[b] < GP_PARAMS_MAX)
            shown[b][nshown[b]++] = p;
    }
}

/* the module and its constants into the menu's windows, then Init with the values in knobs[b] */
static void load(int b)
{
    process_at[b] = 0;                          /* the audio interrupt leaves the windows alone */
    __asm volatile("dsb");
    if (!nmodels[b])
        return;
    const struct window *w = &window[b];
    const uint8_t *entry = entry_of(b, model[b]);
    const uint32_t *e = (const uint32_t *)entry;
    uint32_t total = e[1], code_off = e[2], code_size = e[3], init = e[7], process = e[8];
    uint32_t const_size = total - code_off - code_size;
    if (code_size > w->code_cap || const_size > w->sram_size || init - w->code >= code_size ||
        process - w->code >= code_size)
        return;

    words_zero(w->iram, w->iram_size);
    words_zero(w->sram, w->sram_size);
    bytes_copy(w->code, entry + code_off, code_size);
    bytes_copy(w->sram, entry + code_off + code_size, const_size);
    __asm volatile("dsb\n isb");

    beat_ms[b][0] = tempo_ms;
    uint32_t *second = beat_ms[b];
    if (b == MENU_CAB) {
        cab_word = CABS + 0x1000u + 0x2000u * ((uint32_t)model[b] + 1u) - 4u;
        second = &cab_word;
    }
    module_call_init(init, knobs[b], second);
    __asm volatile("dsb");
    process_at[b] = process;
    safety_feed();                              /* a delay line is megabytes to clear */
}

void fx_setup(void)
{
    flash_whole_chip();
    for (int b = 0; b < GP_BLOCKS; b++)
        find_models(b);
    find_cabs();
    W32(FPDSCR) = FPSCR_APP;                    /* for the FP context of the audio interrupt */
    __asm volatile("vmsr fpscr, %0" :: "r"(FPSCR_APP));
    for (int b = 0; b < GP_BLOCKS; b++) {
        if (nmodels[b])
            defaults(b);
        load(b);
    }
}

void gp_fx_order(const uint8_t *blocks, int n)
{
    norder = 0;
    __asm volatile("dmb");
    for (int k = 0; k < n; k++)
        order[k] = blocks[k];
    __asm volatile("dmb");
    norder = (uint8_t)n;
}

int gp_fx_models(int b) { return nmodels[b]; }

int gp_fx_model(int b) { return model[b]; }

const char *gp_fx_model_name(int b, int i) { return b == MENU_CAB ? cab_name[i] : entry_text(models[b][i], 1); }

const char *gp_fx_model_type(int b, int i)
{
    if (b == MENU_CAB)                          /* 30 guitar cabinets, then the acoustic bodies */
        return i < 30 ? "Guitarra" : "Acústico";
    const char *type = entry_text(models[b][i], 2);
    return type[0] == '/' ? "Volume" : type;             /* the only one of VOL */
}

/* the cabinets share CAB IR's id: theirs is the position in the bank */
uint32_t gp_fx_model_id(int b, int i)
{
    return b == MENU_CAB ? (uint32_t)i : *(const uint32_t *)(models[b][i] + 0x34);
}

void gp_fx_knobs(int b, float out[GP_KNOBS])
{
    for (int i = 0; i < GP_KNOBS; i++)
        out[i] = knobs[b][i];
}

void gp_fx_set_knobs(int b, const float in[GP_KNOBS])
{
    int differs = 0;
    for (int i = 0; i < GP_KNOBS; i++) {
        differs |= knobs[b][i] != in[i];
        knobs[b][i] = in[i];
    }
    if (b == MENU_CAB && differs)               /* CAB IR reads them at Init */
        load(b);
}

int gp_fx_model_cost(int b, int i) { return *(const uint16_t *)(entry_of(b, i) + 0x44); }

void gp_fx_load(int b, int i)
{
    if (i < 0 || i >= nmodels[b])
        return;
    process_at[b] = 0;
    __asm volatile("dsb");
    model[b] = (uint8_t)i;
    defaults(b);
    load(b);
}

const char *gp_fx_name(int b) { return nmodels[b] ? gp_fx_model_name(b, model[b]) : "Sem modelo"; }

int gp_fx_cost(int b) { return nmodels[b] ? gp_fx_model_cost(b, model[b]) : 0; }

int gp_fx_params(int b) { return nshown[b]; }

/* record byte 22, tempo sync: 0x1N = the value follows the tempo while parameter N (its switch) is on, 0x2M = the
   switch. With it on the value is a note division, 0..10 (measured on Pure and Tape in core.emu: 1/1 .. 1/16, the
   order of waveod's param_sync_divisions) */
#define SYNC_VALUE  1
#define SYNC_SWITCH 2
#define DIVISIONS   11
#define QUARTER     4

/* record: name offset, min, max, step, default, then the index in knobs */
void gp_fx_param(int b, int k, struct gp_param *out)
{
    const uint8_t *record = shown[b][k];
    const uint32_t *r = (const uint32_t *)record;
    const float *f = (const float *)record;
    out->name = (const char *)(entry_of(b, model[b]) + r[0]);
    out->min = f[1];
    out->max = f[2];
    out->step = f[3];
    out->value = knobs[b][record[20]];
    out->synced = record[22] >> 4 == SYNC_VALUE && knobs[b][record[22] & 15] >= 0.5f;
    if (out->synced) {
        out->min = 0.0f;
        out->max = DIVISIONS - 1;
        out->step = 1.0f;
    }
}

/* the sync switch at record was turned: its value starts at a quarter note, or goes back to the model's default */
static void sync_switched(int b, const uint8_t *record)
{
    int on = knobs[b][record[20]] >= 0.5f;
    for (int k = 0; k < nshown[b]; k++) {
        const uint8_t *p = shown[b][k];
        if (p[22] >> 4 == SYNC_VALUE && (p[22] & 15) == record[20])
            knobs[b][p[20]] = on ? (float)QUARTER : ((const float *)p)[4];
    }
}

void gp_fx_set(int b, int k, float value)
{
    if (k >= nshown[b] || knobs[b][shown[b][k][20]] == value)
        return;
    knobs[b][shown[b][k][20]] = value;
    struct gp_param p;
    gp_fx_param(b, k, &p);
    if (b == MENU_CAB && same(p.name, "Precision")) {       /* the response is read by Init only */
        gp_fx_mute(1);
        load(b);
        gp_fx_mute(0);
    }
}

int gp_fx_turn(int b, int k, int steps)
{
    struct gp_param p;
    if (k >= nshown[b] || !steps)
        return 0;
    gp_fx_param(b, k, &p);
    int top = (int)((p.max - p.min) / p.step + 0.5f);
    int at = (int)((p.value - p.min) / p.step + 0.5f) + steps;
    at = at < 0 ? 0 : at > top ? top : at;
    float value = at == top ? p.max : p.min + (float)at * p.step;
    gp_fx_set(b, k, value);
    if (value != p.value && shown[b][k][22] >> 4 == SYNC_SWITCH)
        sync_switched(b, shown[b][k]);
    return value != p.value;
}

void gp_fx_enable(int b, int on) { enabled[b] = on ? 1 : 0; }

void gp_fx_outputs(int mono_r, int off)
{
    audio_set_mono(mono_r);
    no_cab = (uint8_t)off;
}

void gp_fx_tempo(int bpm)
{
    tempo_ms = 60000u / (uint32_t)bpm;
    for (int b = 0; b < GP_BLOCKS; b++)
        beat_ms[b][0] = tempo_ms;               /* one word each: the next audio block reads it */
}

static void run(uint32_t b, float *io, float *aux)
{
    if (process_at[b])
        module_call_process(process_at[b], io, FX_FRAMES, knobs[b], aux, &enabled[b], beat_ms[b], extra[b]);
}

/* in the audio interrupt: FX_FRAMES stereo frames, in place; aux holds the input of the chain.
   With an output without the cabinet, as the original (0x1e770 and 0x1e7a6): the cabinet leaves its place and runs
   after the whole chain for the other output only, so that the mono effects behind it cannot undo the split */
void fx_process(float *io, float *aux)
{
    uint32_t n = norder, t = W32(DWT_CYCCNT), off = no_cab;
    int cab = 0;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t b = order[k];
        if (b == MENU_CAB && off)
            cab = 1;
        else
            run(b, io, aux);
    }
    if (cab && off != 3u) {
        uint32_t dry = off - 1u;                /* the channel kept: 0 = L, 1 = R */
        float keep[FX_FRAMES];
        for (int f = 0; f < FX_FRAMES; f++)
            keep[f] = io[2 * f + dry];
        run(MENU_CAB, io, aux);
        for (int f = 0; f < FX_FRAMES; f++)
            io[2 * f + dry] = keep[f];
    }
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
