/*
 * Factory effects of the GP-150, and the user's (vfx.h), in series, from the effect library in flash (update section d, 0x60800000): 12
 * blocks, each a model of any of the original's 12 menus, several of a menu too. A module is loaded as the V1.1.1
 * app loads it - the code to ITCM, the rest of the entry to SDRAM, then Init. The app has one window a menu (its
 * table at OCRAM 0x20258098, which the linker script leaves free) and the modules are linked for it: a block
 * takes that window when it is free, else other memory of the pools below, with the module's addresses moved
 * there (reloc.h). Format: tools/gp150/core/library.py.
 *
 * CAB: one module (CAB IR) whose Init takes a pointer to the response, in the cabinet bank (section e,
 * 0x609c0000); the cabinets are its models. NS ClONE is not loaded: it needs a capture.
 *
 * The bootloader's flash configuration block declares 8 MB to the FlexSPI controller and the library starts at
 * 8 MB: a read there is a bus fault until the size is set to the 16 MB of the chip, as the original does.
 */
#include "engine/gp150/fx.h"
#include "engine/gp150/reloc.h"
#include "engine/gp150/vfx.h"
#include "engine/gp150/windows.h"
#include "platform/safety.h"
#include "engine/chain.h"
#ifndef WAVEOD_LINUX
#include "board/gp150/board.h"
#include "board/gp150/nam.h"
#endif
#include "engine/module_call.h"
#include "ui/gp150/gp_slots.h"
#include "ui/gp150/gp_app.h"
#include "ui/i18n.h"
#ifdef WAVEOD_LINUX
#include "platform/linux/linux.h"
#include "blocks/gp150/gp150.h"
#include <stdio.h>
#include <stdlib.h>
#define PORT_ROOM 8192u                         /* bytes of state a block may take */
static const struct gp150_fx *ported[GP_BLOCKS];        /* the C port the block runs instead of the module */
static uint8_t ported_state[GP_BLOCKS][PORT_ROOM] __attribute__((aligned(16)));
static uint8_t native[GP_BLOCKS];               /* the block runs a NAM capture (platform/linux/nam_block.c) */
static int factory_cabs;                        /* the CAB models from here on are user IRs (platform/linux/ir.c) */
#define USER_IR(menu, i) ((menu) == MENU_CAB && (i) >= factory_cabs)
#else
#define USER_IR(menu, i) 0
#endif

#define LIBRARY     0x60800000u
#define CABS        0x609c0000u         /* records of 0x48 bytes from 0x58, responses of 0x2000 from 0x1000 */
#define CAB_MAX     40
#define NAM_ID      0x03f00000u         /* + the slot: a capture, as a model of the NS menu */
#define USER_IR_ID  0x100u              /* + the slot: a response of the user's, after the factory cabinets */
#define MENU_NS     3
#define MENU_CAB    6
#define MODEL_MAX   250
#define FLEXSPI_MCR0    0x402a8000u
#define FLEXSPI_A1CR0   0x402a8060u         /* flash size in KB */
#define FLEXSPI_STS0    0x402a80e0u
#define MAGIC       0xffaa55aau
#define FPSCR_APP   0x03000000u         /* flush to zero and default NaN, as the original */
#define FPDSCR      0xe000ef3cu
#define DWT_CYCCNT  0xe0001004u
#define BLOCK_CYCLES (600000000u / 48000u * FX_FRAMES)
#define W32(a)      (*(volatile uint32_t *)(uintptr_t)(a))

/* The memory of the blocks: the factory windows (but for the NS one, 96 KB of code, no block takes) and what is
   free around them. Code: above the app (gp150.ld). OCRAM: the state windows. SDRAM: above the screen's memory, in
   the write-back region (system.c), below the frame buffers' one. */
struct pool { uint32_t from, to, align; };      /* a place keeps the factory window's address within `align` */
enum { CODE, IRAM, SRAM, KINDS };
static const struct pool pools[KINDS] = {
    { 0x00020000u, 0x00078000u, 0x400u },
    { 0x20204000u, 0x20258000u, 0x400u },
    { 0x80500000u, 0x81f00000u, 0x10000u },     /* the movw / movt of a module's SDRAM addresses share the movt */
};

/* the model a menu starts with, by preset id; 0 = its first */
static const uint32_t first_id[GP_MENUS] = { [2] = 0x03000000, [8] = 0x04000001,     /* Green OD, G-Chorus, */
                                              [9] = 0x0b000000, [10] = 0x0c000001 };  /* Pure, Hall */

/* the factory's entries in flash, the menu's "None" left out, and the user's in RAM (vfx.h) */
static const uint8_t *models[GP_MENUS][MODEL_MAX] __attribute__((section(".sdram_bss")));
static uint8_t nmodels[GP_MENUS], first[GP_MENUS];
static int8_t menu_of[GP_BLOCKS];               /* -1 = an empty block */
static uint8_t model[GP_BLOCKS];
static uint32_t place[GP_BLOCKS][KINDS];        /* where the block runs; a size of 0 takes no memory */
static char cab_name[CAB_MAX][17];
static uint8_t ncab;                            /* the factory's; the user's responses follow */
static uint8_t user_ir[GP_IR_SLOTS], user_nam[GP_NAM_SLOTS];    /* the slots in use, in order */
static char slot_name[GP_SLOTS][16] __attribute__((section(".sdram_bss")));      /* read once: the check is a CRC */
static uint32_t cab_word[GP_BLOCKS];            /* CAB IR's Init: the response is in the words after this address */

static float knobs[GP_BLOCKS][15];              /* each module reads its own */
static uint32_t beat_ms[GP_BLOCKS][4];          /* Init's second argument and Process's beat */
static float *extra[GP_BLOCKS][4];
static uint32_t tempo_ms = 500;                  /* a beat: 120 BPM */
static uint8_t enabled[GP_BLOCKS];
static uint32_t process_at[GP_BLOCKS];          /* 0 = not loaded: the audio passes it by */
static const uint8_t *shown[GP_BLOCKS][GP_PARAMS_MAX];    /* parameter records on the screen */
static uint8_t nshown[GP_BLOCKS];
/* the chain the audio runs: written whole into the one not in use, then switched */
static struct path {
    uint8_t n, order[GP_BLOCKS];
    struct chain_prog prog;             /* the routing's steps over `order`; prog.n = 0: in series */
} paths[2];
static volatile uint8_t path_cur;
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

static void add_model(int menu, const uint8_t *entry)
{
    if (nmodels[menu] == MODEL_MAX)
        return;
    int at = nmodels[menu];                     /* after the last of its type: the lists go type by type */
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

/* The USB Loop, a model of the AMP menu with no module of its own (a library entry laid out as in
   tools/gp150/core/library.py, nothing to load): its place in the chain is the loop's insertion point, and the
   audio code does the rest (audio_loop_insert). One knob: how much of the return replaces the signal. */
#define LOOP_ID   0x04ff0001u
static const struct {
    uint32_t head[13];                          /* the entry's header: only the magic is read */
    uint32_t id, name, type, link;              /* meta, at 0x34 */
    uint16_t cost, nparams;
    uint32_t params;
    uint32_t pname;                             /* the parameter, 24 bytes */
    float min, max, step, value;
    uint8_t knob, f1, f2, f3;
    char text[12], type_text[4], pname_text[4];
} loop_entry = {
    .head = { [1] = 0x7c, [4] = 0x34, [5] = LOOP_ID, [9] = MAGIC },
    .id = LOOP_ID, .name = 0x64, .type = 0x70, .link = (uint32_t)-1,
    .cost = 1, .nparams = 1, .params = 0x4c,
    .pname = 0x74, .min = 0.0f, .max = 100.0f, .step = 1.0f, .value = 100.0f,
    .text = "USB Loop", .type_text = "USB", .pname_text = "Mix",
};
_Static_assert(__builtin_offsetof(__typeof__(loop_entry), text) == 0x64, "loop entry layout");
static uint8_t is_loop[GP_BLOCKS];              /* the block holds the USB Loop */

/* A NAM capture, a model of the NS menu (nam.h): the entry stands for all of them, names come from the slots */
#define NAM_PARAM(n, k) { offsetof_text(n), 0.0f, 100.0f, 1.0f, 50.0f, k, 0, 0, 0 }
struct param_record { uint32_t name; float min, max, step, value; uint8_t knob, f1, f2, f3; };
static const struct {
    uint32_t head[13];
    uint32_t id, name, type, link;
    uint16_t cost, nparams;
    uint32_t params;
    struct param_record p[5];
    char text[12], type_text[4], pname[5][8];
} capture_entry = {
#define offsetof_text(n) (0x4c + 5 * 24 + 12 + 4 + 8 * (n))
    .head = { [1] = 0x144, [4] = 0x34, [5] = NAM_ID, [9] = MAGIC },
    .id = NAM_ID, .name = 0x4c + 5 * 24, .type = 0x4c + 5 * 24 + 12, .link = (uint32_t)-1,
    .cost = 40, .nparams = 5, .params = 0x4c,
    .p = { NAM_PARAM(0, 0), NAM_PARAM(1, 1), NAM_PARAM(2, 2), NAM_PARAM(3, 3), NAM_PARAM(4, 4) },
    .text = "NAM", .type_text = "NAM", .pname = { "Gain", "Volume", "Bass", "Middle", "Treble" },
};
_Static_assert(__builtin_offsetof(__typeof__(capture_entry), pname) == offsetof_text(0), "nam entry layout");
static uint8_t is_nam[GP_BLOCKS];               /* the block runs a capture */

static uint32_t id_of(const uint8_t *entry) { return *(const uint32_t *)(entry + 0x34); }

/* not installed from a container (flag of the VFX specification's 0x1001): the factory's, and the firmware's own
   models (the USB Loop, the user's captures) */
static int built_in(const uint8_t *entry)
{
    return (uint32_t)(uintptr_t)entry - LIBRARY < 0x200000u || entry == (const uint8_t *)&loop_entry ||
           entry == (const uint8_t *)&capture_entry;
}

static void find_models(int menu)
{
    const uint8_t *lib = (const uint8_t *)(uintptr_t)LIBRARY;
    const uint32_t *head = (const uint32_t *)lib;
    if ((uint32_t)menu >= head[5] || menu == MENU_NS)
        return;
    const uint32_t *l = (const uint32_t *)(lib + head[6 + menu]);
    for (uint32_t i = 0; i < l[0] && i < 256; i++) {
        const uint32_t *e = (const uint32_t *)(lib + l[1 + i]);
        const uint8_t *entry = (const uint8_t *)e;
        if (e[9] == MAGIC && !same(entry_text(entry, 2), "None"))    /* +0x24 magic */
            add_model(menu, entry);
    }
#ifndef WAVEOD_LINUX
    if (menu == 4)
        add_model(menu, (const uint8_t *)&loop_entry);
#endif
    for (int i = 0; i < vfx_count(); i++) {
        int of, known = 0;
        const uint8_t *entry = vfx_entry(i, &of);
        for (int k = 0; k < nmodels[menu]; k++)
            known |= id_of(models[menu][k]) == id_of(entry);        /* the factory's stays: presets go by id */
        if (of == menu && !known)
            add_model(menu, entry);
    }
#ifdef WAVEOD_LINUX
    for (int i = 0; menu == NAM_MENU && nam_entry(i); i++)
        add_model(menu, nam_entry(i));
#endif
    for (int k = 0; k < nmodels[menu]; k++)
        if (first_id[menu] && id_of(models[menu][k]) == first_id[menu])
            first[menu] = (uint8_t)k;
}

/* for the computer: the factory's in the order of the list, then the user's */
const uint8_t *fx_entry(int menu, int index, int *count, int *installed)
{
#ifdef WAVEOD_LINUX
    if (menu == MENU_CAB) {                     /* the user IRs are what was installed there */
        *count = ir_count();
        *installed = 1;
        return ir_entry(index);
    }
#endif
    *count = menu == MENU_CAB ? 0 : nmodels[menu];
    for (*installed = 0; *installed < 2; ++*installed)
        for (int k = 0; k < *count; k++)
            if (built_in(models[menu][k]) == !*installed && !index--)
                return models[menu][k];
    return 0;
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
    nmodels[MENU_CAB] = ncab = (uint8_t)n;
#ifdef WAVEOD_LINUX
    factory_cabs = n;
    if (n) {
        ir_describe(models[MENU_CAB][0]);
        nmodels[MENU_CAB] = (uint8_t)(n + ir_count());
    }
#endif
}

#ifndef WAVEOD_LINUX                            /* wavebox has its own IRs and captures (platform/linux) */
/* the user's slots into the lists: responses after the factory cabinets, captures as the NS menu's models */
static int used_slot(int i)
{
    const struct gp_slot *h = gp_slot(i);
    for (int k = 0; h && k < 16; k++)
        slot_name[i][k] = h->name[k];
    return h != 0;
}

static void find_slots(void)
{
    int n = 0;
    if (nmodels[MENU_CAB]) {                    /* there is an engine to play them */
        for (int i = 0; i < GP_IR_SLOTS; i++)
            if (used_slot(i))
                user_ir[n++] = (uint8_t)i;
        nmodels[MENU_CAB] = (uint8_t)(ncab + n);
    }
    n = 0;
    for (int i = 0; i < GP_NAM_SLOTS; i++)
        if (used_slot(GP_IR_SLOTS + i)) {
            user_nam[n] = (uint8_t)i;
            models[MENU_NS][n++] = (const uint8_t *)&capture_entry;
        }
    nmodels[MENU_NS] = (uint8_t)n;
}
#endif

static const uint8_t *entry_in(int menu, int i) { return models[menu][menu == MENU_CAB ? 0 : i]; }
static const uint8_t *entry_of(int b, int i) { return entry_in(menu_of[b], i); }

#ifdef WAVEOD_LINUX
/* A Linux process (tools/wavebox): the library is a file mapped at LIBRARY, the cycle counter is the clock at the
   pedal's 600 MHz, and the caches of the code just written have to be told (the pedal's barriers do not do that) */
#include <time.h>
static void flash_whole_chip(void) {}
static uint32_t cycles(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(((uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec) * 3u / 5u);
}
#define CODE_WRITTEN(at, n) __builtin___clear_cache((char *)(uintptr_t)(at), (char *)(uintptr_t)((at) + (n)))
#else
static uint32_t cycles(void) { return W32(DWT_CYCCNT); }
#define CODE_WRITTEN(at, n) ((void)0)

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
#endif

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

static uint32_t size_of(int menu, int kind)
{
    const struct window *w = &window[menu];
    return kind == CODE ? w->code_cap : kind == IRAM ? w->iram_size : w->sram_size;
}

static uint32_t home_of(int menu, int kind)
{
    const struct window *w = &window[menu];
    return kind == CODE ? w->code : kind == IRAM ? w->iram : w->sram;
}

/* the block whose memory of a kind crosses [at, at + size), or -1 */
static int taken(int kind, uint32_t at, uint32_t size)
{
    for (int b = 0; b < GP_BLOCKS; b++) {
        if (menu_of[b] < 0 || !nmodels[menu_of[b]])
            continue;
        uint32_t from = place[b][kind], n = size_of(menu_of[b], kind);
        if (n && at < from + n && from < at + size)
            return b;
    }
    return -1;
}

/* a free place for a menu's memory of a kind: its factory window, else the first one at or above `from`; 0 = none */
static uint32_t find_place(int menu, int kind, uint32_t from)
{
    const struct pool *p = &pools[kind];
    uint32_t size = size_of(menu, kind), home = home_of(menu, kind), rest = home & (p->align - 1u);
    if (!size || (!from && taken(kind, home, size) < 0))
        return home;
    uint32_t at = from ? from : p->from;
    for (;;) {
        at += (rest - at) & (p->align - 1u);
        if (at + size > p->to || at + size < at)
            return 0;
        int b = taken(kind, at, size);
        if (b < 0)
            return at;
        at = place[b][kind] + size_of(menu_of[b], kind);
    }
}

/* the module and its constants into the block's memory, then Init with the values in knobs[b]; -1 = it cannot run
   there */
static int load(int b)
{
    process_at[b] = 0;                          /* the audio interrupt leaves the windows alone */
    is_loop[b] = 0;
    is_nam[b] = 0;
    __asm volatile("dsb");
#ifdef WAVEOD_LINUX
    audio_sync();
    native[b] = 0;
    ported[b] = NULL;
    nam_unload(b);
#endif
    int menu = menu_of[b];
    if (menu < 0 || !nmodels[menu])
        return 0;
    const struct window *w = &window[menu];
    const uint8_t *entry = entry_of(b, model[b]);
#ifdef WAVEOD_LINUX
    if (nam_is(entry)) {
        native[b] = 1;
        process_at[b] = (uint32_t)nam_load(b, entry);       /* only says it is loaded: run() calls nam_process */
        return 0;
    }
#endif
    if (entry == (const uint8_t *)&loop_entry) {        /* nothing to load: the audio code is the module */
        is_loop[b] = 1;
        return 0;
    }
#ifndef WAVEOD_LINUX
    if (entry == (const uint8_t *)&capture_entry) {
        for (int other = 0; other < GP_BLOCKS; other++)
            if (is_nam[other])
                return 0;                       /* one at a time: this one passes the signal through */
        if (!gp_nam_load(place[b][IRAM], w->iram_size, place[b][CODE], w->code_cap,
                         gp_slot_data(GP_IR_SLOTS + user_nam[model[b]]), knobs[b])) {
            __asm volatile("dsb\n isb");
            is_nam[b] = 1;
        }
        return 0;
    }
#endif
    const uint32_t *e = (const uint32_t *)entry;
    uint32_t total = e[1], code_off = e[2], code_size = e[3], init = e[7], process = e[8];
    uint32_t const_size = total - code_off - code_size;
    if (code_size > w->code_cap || const_size > w->sram_size || init - w->code >= code_size ||
        process - w->code >= code_size)
        return 0;

    uint32_t code = place[b][CODE], iram = place[b][IRAM], sram = place[b][SRAM];
    words_zero(iram, w->iram_size);
    words_zero(sram, w->sram_size);
    bytes_copy(code, entry + code_off, code_size);
    /* the state a module keeps after its code: without this it starts with the previous model's (AMP Z38 CL sounds
       different for it, tools/wavebox/fxprobe) */
    uint32_t tail = (code_size + 3u) & ~3u;
    if (tail < w->code_cap)
        words_zero(code + tail, w->code_cap - tail);
    bytes_copy(sram, entry + code_off + code_size, const_size);
    if (code != w->code || iram != w->iram || sram != w->sram) {
        const struct reloc_region r[RELOC_REGIONS] = { { w->code, w->code_cap, code }, { w->iram, w->iram_size, iram },
                                                       { w->sram, w->sram_size, sram } };
        void *to = (void *)(uintptr_t)code;
        if (reloc_follow(entry + code_off, code_size, w->code, init, process))
            return -1;
        reloc_words(to, entry + code_off, code_size, r);
        if (reloc_movs(to, entry + code_off, code_size, r))
            return -1;
    }
    CODE_WRITTEN(code, code_size);
    __asm volatile("dsb\n isb");

    beat_ms[b][0] = tempo_ms;
    uint32_t *second = beat_ms[b];
    if (menu == MENU_CAB) {
        cab_word[b] = CABS + 0x1000u + 0x2000u * ((uint32_t)model[b] + 1u) - 4u;
#ifdef WAVEOD_LINUX
        if (USER_IR(menu, model[b]))
            cab_word[b] = ir_word(model[b] - factory_cabs);
#else
        if (model[b] >= ncab)
            cab_word[b] = 0x60000000u + gp_slot_at(user_ir[model[b] - ncab]) - 4u;
#endif
        second = &cab_word[b];
    }
    module_call_init(init - w->code + code, knobs[b], second);
#ifdef WAVEOD_LINUX
    /* effects with a C port (blocks/gp150); WAVEOD_NATIVE=0 keeps the modules */
    const char *off = getenv("WAVEOD_NATIVE");
    for (int i = 0; i < GP150_PORTS && !(off && *off == '0'); i++) {
        const struct gp150_fx *fx = gp150_ports[i];
        if (fx->id != id_of(entry) || fx->size > PORT_ROOM)
            continue;
        fx->init(ported_state[b], knobs[b]);
        ported[b] = fx;
        printf("native: %s in block %d\n", fx->name, b);
    }
#endif
    __asm volatile("dsb");
    process_at[b] = process - w->code + code;
    safety_feed();                              /* a delay line is megabytes to clear */
    return 0;
}

int gp_fx_assign(int b, int menu)
{
    if (menu >= GP_MENUS)
        return -1;
    if (menu == menu_of[b])
        return 0;
    process_at[b] = 0;
    is_loop[b] = 0;
    is_nam[b] = 0;
    __asm volatile("dsb");
#ifdef WAVEOD_LINUX
    audio_sync();
    native[b] = 0;
    ported[b] = NULL;
    nam_unload(b);
#endif
    menu_of[b] = -1;
    nshown[b] = 0;
    for (int i = 0; i < GP_KNOBS; i++)
        knobs[b][i] = 0.0f;
    if (menu < 0 || !nmodels[menu]) {
        menu_of[b] = (int8_t)(menu < 0 ? -1 : menu);
        return 0;
    }
    model[b] = first[menu];
    /* the factory's place first; where a module cannot be moved there (reloc.h), the next places of the code and
       OCRAM pools */
    for (uint32_t attempt = 0; attempt < 64u; attempt++) {
        for (int kind = 0; kind < KINDS; kind++) {
            uint32_t from = attempt && kind != SRAM ? pools[kind].from + (attempt - 1u) * pools[kind].align : 0;
            place[b][kind] = find_place(menu, kind, from);
            if (!place[b][kind] && size_of(menu, kind))
                return -1;
        }
        menu_of[b] = (int8_t)menu;
        defaults(b);
        if (!load(b))
            return 0;
        menu_of[b] = -1;
        nshown[b] = 0;
    }
    return -1;
}

int gp_fx_menu(int b) { return menu_of[b]; }

void fx_setup(int installed)
{
    flash_whole_chip();
    vfx_init(installed);
    for (int m = 0; m < GP_MENUS; m++)
        find_models(m);
    find_cabs();
#ifndef WAVEOD_LINUX
    find_slots();
#endif
    for (int b = 0; b < GP_BLOCKS; b++)
        menu_of[b] = -1;                        /* the presets say what each one is (gp_presets_init) */
    W32(FPDSCR) = FPSCR_APP;                    /* for the FP context of the audio interrupt */
    __asm volatile("vmsr fpscr, %0" :: "r"(FPSCR_APP));
}

void gp_fx_order(const uint8_t *blocks, int n, const struct chain_prog *prog)
{
    int next = path_cur ^ 1;
    struct path *p = &paths[next];
    p->n = (uint8_t)n;
    for (int k = 0; k < n; k++)
        p->order[k] = blocks[k];
    p->prog = *prog;
    __asm volatile("dmb");
    path_cur = (uint8_t)next;
}

int gp_fx_models(int b) { return menu_of[b] < 0 ? 0 : nmodels[menu_of[b]]; }

int gp_fx_model(int b) { return model[b]; }

static const char *name_in(int menu, int i)
{
#ifdef WAVEOD_LINUX
    if (USER_IR(menu, i))
        return ir_name(i - factory_cabs);
#endif
    if (menu == MENU_CAB)
        return i < ncab ? cab_name[i] : slot_name[user_ir[i - ncab]];
#ifndef WAVEOD_LINUX
    if (menu == MENU_NS)
        return slot_name[GP_IR_SLOTS + user_nam[i]];
#endif
    return entry_text(models[menu][i], 1);
}

const char *gp_fx_model_name(int b, int i) { return name_in(menu_of[b], i); }

static const char *type_in(int menu, int i)
{
    if (USER_IR(menu, i))
        return "User IR";
    if (menu == MENU_CAB)                       /* 30 guitar cabinets, then the acoustic bodies */
        return i >= ncab ? "USER IR" : i < 30 ? T(MSG_SETTINGS_IN_GUITAR) : T(MSG_GP150_ACOUSTIC);
    const char *type = entry_text(models[menu][i], 2);
    return type[0] == '/' ? "Volume" : type;             /* the only one of VOL */
}

const char *gp_fx_model_type(int b, int i) { return type_in(menu_of[b], i); }

/* the cabinets share CAB IR's id: theirs is the position in the bank */
static uint32_t id_in(int menu, int i)
{
#ifdef WAVEOD_LINUX
    if (USER_IR(menu, i))                       /* by its number: stays when others come and go */
        return 0x100u + (uint32_t)ir_slot(i - factory_cabs);
#else
    if (menu == MENU_NS)
        return NAM_ID + user_nam[i];
#endif
    if (menu == MENU_CAB)
        return i < ncab ? (uint32_t)i : USER_IR_ID + user_ir[i - ncab];
    return id_of(models[menu][i]);
}

uint32_t gp_fx_model_id(int b, int i) { return id_in(menu_of[b], i); }

/* the original's id of a cabinet, a user IR's included */
uint32_t gp_fx_cab_id(int i)
{
#ifdef WAVEOD_LINUX
    if (i >= factory_cabs && i < nmodels[MENU_CAB])
        return 0x0a100000u + (uint32_t)ir_slot(i - factory_cabs) - 1u;
#else
    if (i >= ncab && i < nmodels[MENU_CAB])
        return 0x0a100000u + user_ir[i - ncab];
#endif
    const uint8_t *r = (const uint8_t *)(uintptr_t)(CABS + 0x58u + 0x48u * (uint32_t)i);
    return i >= 0 && i < ncab ? *(const uint32_t *)(r + 4) : 0;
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
    if (menu_of[b] == MENU_CAB && differs)      /* CAB IR reads them at Init */
        load(b);
}

int gp_fx_model_cost(int b, int i) { return *(const uint16_t *)(entry_of(b, i) + 0x44); }

void gp_fx_load(int b, int i)
{
    if (i < 0 || i >= gp_fx_models(b))
        return;
    process_at[b] = 0;
    __asm volatile("dsb");
#ifdef WAVEOD_LINUX
    audio_sync();                               /* before the knobs change under the block in progress */
#endif
    model[b] = (uint8_t)i;
    defaults(b);
    load(b);
}

const char *gp_fx_name(int b) { return gp_fx_models(b) ? gp_fx_model_name(b, model[b]) : T(MSG_GP150_NO_MODEL); }

int gp_fx_cost(int b) { return gp_fx_models(b) ? gp_fx_model_cost(b, model[b]) : 0; }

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

/* ---- the catalogue of the remote editors (box_msgs.c): a menu's models, loaded in a block or not ---------------- */

/* parameter k of an entry's records (as defaults() reads them), 0 past the last */
static const uint8_t *record_of(const uint8_t *entry, int k)
{
    const uint8_t *meta = entry + 0x34;
    uint32_t nparams = *(const uint16_t *)(meta + 0x12), at = ((const uint32_t *)meta)[5];
    for (uint32_t i = 0; i < nparams && i < 15; i++) {
        const uint8_t *p = entry + at + 24 * i;
        if (p[20] < 15 && !k--)
            return p;
    }
    return 0;
}

static struct gp_param param_in(const uint8_t *entry, const uint8_t *p)
{
    const float *f = (const float *)p;
    return (struct gp_param){ .name = (const char *)(entry + *(const uint32_t *)p), .min = f[1], .max = f[2],
                              .step = f[3], .value = f[4] };
}

int gp_fx_items(int menu) { return menu >= 0 && menu < GP_MENUS ? nmodels[menu] : 0; }

int gp_fx_item(int menu, int i, struct gp_item *out)
{
    if (i < 0 || i >= gp_fx_items(menu))
        return 0;
    const uint8_t *entry = entry_in(menu, i), *p;
    out->name = name_in(menu, i);
    out->type = type_in(menu, i);
    out->id = menu == MENU_CAB ? gp_fx_cab_id(i) : id_in(menu, i);      /* as gp_app_remote_model takes it */
    out->cost = *(const uint16_t *)(entry + 0x44);
    out->n = 0;
    while (out->n < GP_PARAMS_MAX && out->n < GP_KNOBS && (p = record_of(entry, out->n)) != 0) {
        struct gp_param q = param_in(entry, p);
        out->param[out->n].name = q.name;
        out->param[out->n].min = q.min;
        out->param[out->n].max = q.max;
        out->param[out->n].step = q.step;
        out->param[out->n].def = q.value;
        out->param[out->n].knob = p[20];
        out->param[out->n++].sync = p[22];
    }
    for (int k = 0; k < out->n; k++) {          /* the record's sync names a knob of the module; here a parameter is its place */
        uint8_t sync = out->param[k].sync, to = 0;
        for (int j = 0; sync && j < out->n; j++)
            if (out->param[j].knob == (sync & 15))
                to = (uint8_t)((sync & 0xf0) | j);
        out->param[k].sync = to;
    }
    return 1;
}

/* the model with this id (else the one at `index`), looked at without loading it */
int gp_fx_peek(int menu, int index, uint32_t id, struct gp_peek *out)
{
    int n = gp_fx_items(menu), at = -1;
    if (menu == MENU_CAB)
        at = index >= 0 && index < n ? index : -1;
    for (int i = 0; at < 0 && i < n; i++)
        if (id_in(menu, i) == id)
            at = i;
    if (at < 0 && index >= 0 && index < n)
        at = index;
    if (at < 0)
        return 0;
    const uint8_t *entry = entry_in(menu, at), *p;
    out->name = name_in(menu, at);
    out->n = 0;
    while (out->n < GP_PARAMS_MAX && out->n < GP_KNOBS && (p = record_of(entry, out->n)) != 0) {
        out->knob[out->n] = p[20];
        out->param[out->n++] = param_in(entry, p);
    }
    return 1;
}

int gp_fx_param_knob(int b, int k) { return k >= 0 && k < nshown[b] ? shown[b][k][20] : -1; }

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
    if (menu_of[b] == MENU_CAB && same(p.name, "Precision")) {       /* the response is read by Init only */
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

int gp_fx_set_knob(int b, int knob, float value)
{
    struct gp_param p;
    for (int k = 0; k < nshown[b]; k++) {
        if (shown[b][k][20] != knob)
            continue;
        gp_fx_param(b, k, &p);
        value = value < p.min ? p.min : value > p.max ? p.max : value;
        gp_fx_set(b, k, value);
        if (value != p.value && shown[b][k][22] >> 4 == SYNC_SWITCH)
            sync_switched(b, shown[b][k]);
        return value != p.value;
    }
    return 0;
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

/* a slot was written or erased: the lists again, and the blocks that hold one of them by its id */
void gp_fx_slots_changed(void)
{
    int menu[GP_BLOCKS];
    uint32_t id[GP_BLOCKS];
    float keep[GP_BLOCKS][GP_KNOBS];
    gp_fx_mute(1);
    for (int b = 0; b < GP_BLOCKS; b++) {       /* all out first: the lists are about to move */
        menu[b] = menu_of[b] == MENU_CAB || menu_of[b] == MENU_NS ? menu_of[b] : -1;
        if (menu[b] < 0)
            continue;
        id[b] = gp_fx_models(b) ? gp_fx_model_id(b, model[b]) : ~0u;
        gp_fx_knobs(b, keep[b]);
        gp_fx_assign(b, -1);
    }
    nmodels[MENU_CAB] = ncab;
#ifndef WAVEOD_LINUX
    find_slots();
#endif
    for (int b = 0; b < GP_BLOCKS; b++) {
        if (menu[b] < 0 || gp_fx_assign(b, menu[b]))
            continue;
        for (int i = 0; i < gp_fx_models(b); i++)
            if (gp_fx_model_id(b, i) == id[b]) {
                gp_fx_load(b, i);
                gp_fx_set_knobs(b, keep[b]);
                break;
            }
    }
    gp_fx_mute(0);
}

static void run(uint32_t b, float *io, float *aux)
{
#ifdef WAVEOD_LINUX
    if (process_at[b] && native[b]) {
        nam_process((int)b, io, knobs[b], enabled[b]);
        return;
    }
    if (process_at[b] && ported[b]) {
        ported[b]->process(ported_state[b], io, FX_FRAMES, knobs[b], enabled[b]);
        return;
    }
#else
    if (is_nam[b]) {
        if (enabled[b])
            gp_nam_process(place[b][IRAM], io, FX_FRAMES, knobs[b]);
        return;
    }
    if (is_loop[b]) {
        if (enabled[b])
            audio_loop_insert(io, FX_FRAMES, knobs[b][0]);
        return;
    }
#endif
    if (process_at[b])
        module_call_process(process_at[b], io, FX_FRAMES, knobs[b], aux, &enabled[b], beat_ms[b], extra[b]);
}

/* a run of blocks of a lane: a cabinet in it leaves the side without cabinets as it was */
struct span {
    const struct path *path;
    int pos;
    uint32_t no_cab;
};

static void run_span(void *ctx, int n, float *io, float *aux)
{
    struct span *s = ctx;
    for (int end = s->pos + n; s->pos < end && s->pos < s->path->n; s->pos++) {
        uint32_t b = s->path->order[s->pos];
        if (menu_of[b] != MENU_CAB || !s->no_cab) {
            run(b, io, aux);
        } else if (s->no_cab != 3u) {
            uint32_t dry = s->no_cab - 1u;      /* the channel kept: 0 = L, 1 = R */
            float keep[FX_FRAMES];
            for (int f = 0; f < FX_FRAMES; f++)
                keep[f] = io[2 * f + dry];
            run(b, io, aux);
            for (int f = 0; f < FX_FRAMES; f++)
                io[2 * f + dry] = keep[f];
        }
    }
}

/* in the audio interrupt: FX_FRAMES stereo frames, in place; aux holds the input of the chain.
   With an output without the cabinet, as the original (0x1e770 and 0x1e7a6): the cabinets leave their places and run
   after the whole chain for the other output only, so that the mono effects behind them cannot undo the split.
   With lanes (engine/chain_prog.c) each cabinet runs in its place, as waveod */
void fx_process(float *io, float *aux)
{
    const struct path *p = &paths[path_cur];
    uint32_t n = p->n, t = cycles(), off = no_cab;
    int cab = 0;
    if (p->prog.n) {
        struct span s = { p, 0, off };
        static float *none[3];                  /* no FX loop nor AUX IN here: the plain modes use neither */
        chain_prog_run(&p->prog, io, aux, none, FX_FRAMES, run_span, &s);
    } else {
        for (uint32_t k = 0; k < n; k++) {
            uint32_t b = p->order[k];
            if (menu_of[b] == MENU_CAB && off)
                cab = 1;
            else
                run(b, io, aux);
        }
    }
    if (cab && off != 3u) {
        uint32_t dry = off - 1u;                /* the channel kept: 0 = L, 1 = R */
        float keep[FX_FRAMES];
        for (int f = 0; f < FX_FRAMES; f++)
            keep[f] = io[2 * f + dry];
        for (uint32_t k = 0; k < n; k++)
            if (menu_of[p->order[k]] == MENU_CAB)
                run(p->order[k], io, aux);
        for (int f = 0; f < FX_FRAMES; f++)
            io[2 * f + dry] = keep[f];
    }
    t = cycles() - t;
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
