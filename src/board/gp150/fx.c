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
#include "board/gp150/board.h"
#include "board/gp150/reloc.h"
#include "board/gp150/vfx.h"
#include "board/gp150/windows.h"
#include "platform/safety.h"
#include "board/gp150/nam.h"
#include "engine/module_call.h"
#include "ui/gp150/gp_slots.h"
#include "ui/gp150/gp_app.h"
#include "ui/i18n.h"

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
static uint8_t ir_slot[GP_IR_SLOTS], nam_slot[GP_NAM_SLOTS];    /* the slots in use, in order */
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
} nam_entry = {
#define offsetof_text(n) (0x4c + 5 * 24 + 12 + 4 + 8 * (n))
    .head = { [1] = 0x144, [4] = 0x34, [5] = NAM_ID, [9] = MAGIC },
    .id = NAM_ID, .name = 0x4c + 5 * 24, .type = 0x4c + 5 * 24 + 12, .link = (uint32_t)-1,
    .cost = 40, .nparams = 5, .params = 0x4c,
    .p = { NAM_PARAM(0, 0), NAM_PARAM(1, 1), NAM_PARAM(2, 2), NAM_PARAM(3, 3), NAM_PARAM(4, 4) },
    .text = "NAM", .type_text = "NAM", .pname = { "Gain", "Volume", "Bass", "Middle", "Treble" },
};
_Static_assert(__builtin_offsetof(__typeof__(nam_entry), pname) == offsetof_text(0), "nam entry layout");
static uint8_t is_nam[GP_BLOCKS];               /* the block runs a capture */

static uint32_t id_of(const uint8_t *entry) { return *(const uint32_t *)(entry + 0x34); }

static int from_factory(const uint8_t *entry) { return (uint32_t)(uintptr_t)entry - LIBRARY < 0x200000u; }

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
    if (menu == 4)
        add_model(menu, (const uint8_t *)&loop_entry);
    for (int i = 0; i < vfx_count(); i++) {
        int of, known = 0;
        const uint8_t *entry = vfx_entry(i, &of);
        for (int k = 0; k < nmodels[menu]; k++)
            known |= id_of(models[menu][k]) == id_of(entry);        /* the factory's stays: presets go by id */
        if (of == menu && !known)
            add_model(menu, entry);
    }
    for (int k = 0; k < nmodels[menu]; k++)
        if (first_id[menu] && id_of(models[menu][k]) == first_id[menu])
            first[menu] = (uint8_t)k;
}

/* for the computer: the factory's in the order of the list, then the user's */
const uint8_t *fx_entry(int menu, int index, int *count, int *installed)
{
    *count = menu == MENU_CAB ? 0 : nmodels[menu];
    for (*installed = 0; *installed < 2; ++*installed)
        for (int k = 0; k < *count; k++)
            if (from_factory(models[menu][k]) == !*installed && !index--)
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
}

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
                ir_slot[n++] = (uint8_t)i;
        nmodels[MENU_CAB] = (uint8_t)(ncab + n);
    }
    n = 0;
    for (int i = 0; i < GP_NAM_SLOTS; i++)
        if (used_slot(GP_IR_SLOTS + i)) {
            nam_slot[n] = (uint8_t)i;
            models[MENU_NS][n++] = (const uint8_t *)&nam_entry;
        }
    nmodels[MENU_NS] = (uint8_t)n;
}

static const uint8_t *entry_in(int menu, int i) { return models[menu][menu == MENU_CAB ? 0 : i]; }
static const uint8_t *entry_of(int b, int i) { return entry_in(menu_of[b], i); }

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
    int menu = menu_of[b];
    if (menu < 0 || !nmodels[menu])
        return 0;
    const struct window *w = &window[menu];
    const uint8_t *entry = entry_of(b, model[b]);
    if (entry == (const uint8_t *)&loop_entry) {        /* nothing to load: the audio code is the module */
        is_loop[b] = 1;
        return 0;
    }
    if (entry == (const uint8_t *)&nam_entry) {
        for (int other = 0; other < GP_BLOCKS; other++)
            if (is_nam[other])
                return 0;                       /* one at a time: this one passes the signal through */
        if (!gp_nam_load(place[b][IRAM], w->iram_size, place[b][CODE], w->code_cap,
                         gp_slot_data(GP_IR_SLOTS + nam_slot[model[b]]), knobs[b])) {
            __asm volatile("dsb\n isb");
            is_nam[b] = 1;
        }
        return 0;
    }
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
    __asm volatile("dsb\n isb");

    beat_ms[b][0] = tempo_ms;
    uint32_t *second = beat_ms[b];
    if (menu == MENU_CAB) {
        cab_word[b] = model[b] < ncab ? CABS + 0x1000u + 0x2000u * ((uint32_t)model[b] + 1u) - 4u
                                      : 0x60000000u + gp_slot_at(ir_slot[model[b] - ncab]) - 4u;
        second = &cab_word[b];
    }
    module_call_init(init - w->code + code, knobs[b], second);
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
    find_slots();
    for (int b = 0; b < GP_BLOCKS; b++)
        menu_of[b] = -1;                        /* the presets say what each one is (gp_presets_init) */
    W32(FPDSCR) = FPSCR_APP;                    /* for the FP context of the audio interrupt */
    __asm volatile("vmsr fpscr, %0" :: "r"(FPSCR_APP));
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

int gp_fx_models(int b) { return menu_of[b] < 0 ? 0 : nmodels[menu_of[b]]; }

int gp_fx_model(int b) { return model[b]; }

static const char *name_in(int menu, int i)
{
    if (menu == MENU_CAB)
        return i < ncab ? cab_name[i] : slot_name[ir_slot[i - ncab]];
    if (menu == MENU_NS)
        return slot_name[GP_IR_SLOTS + nam_slot[i]];
    return entry_text(models[menu][i], 1);
}

const char *gp_fx_model_name(int b, int i) { return name_in(menu_of[b], i); }

const char *gp_fx_model_type(int b, int i)
{
    if (menu_of[b] == MENU_CAB)                 /* 30 guitar cabinets, then the acoustic bodies */
        return i >= ncab ? "USER IR" : i < 30 ? T(MSG_SETTINGS_IN_GUITAR) : T(MSG_GP150_ACOUSTIC);
    const char *type = entry_text(models[menu_of[b]][i], 2);
    return type[0] == '/' ? "Volume" : type;             /* the only one of VOL */
}

/* the cabinets share CAB IR's id: theirs is the position in the bank */
uint32_t gp_fx_model_id(int b, int i)
{
    if (menu_of[b] == MENU_NS)
        return NAM_ID + nam_slot[i];
    if (menu_of[b] == MENU_CAB)
        return i < ncab ? (uint32_t)i : USER_IR_ID + ir_slot[i - ncab];
    return id_of(models[menu_of[b]][i]);
}

uint32_t gp_fx_cab_id(int i)
{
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

int gp_fx_param_knob(int b, int k) { return shown[b][k][20]; }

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
    find_slots();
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
    if (process_at[b])
        module_call_process(process_at[b], io, FX_FRAMES, knobs[b], aux, &enabled[b], beat_ms[b], extra[b]);
}

/* in the audio interrupt: FX_FRAMES stereo frames, in place; aux holds the input of the chain.
   With an output without the cabinet, as the original (0x1e770 and 0x1e7a6): the cabinets leave their places and run
   after the whole chain for the other output only, so that the mono effects behind them cannot undo the split */
void fx_process(float *io, float *aux)
{
    uint32_t n = norder, t = W32(DWT_CYCCNT), off = no_cab;
    int cab = 0;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t b = order[k];
        if (menu_of[b] == MENU_CAB && off)
            cab = 1;
        else
            run(b, io, aux);
    }
    if (cab && off != 3u) {
        uint32_t dry = off - 1u;                /* the channel kept: 0 = L, 1 = R */
        float keep[FX_FRAMES];
        for (int f = 0; f < FX_FRAMES; f++)
            keep[f] = io[2 * f + dry];
        for (uint32_t k = 0; k < n; k++)
            if (menu_of[order[k]] == MENU_CAB)
                run(order[k], io, aux);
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
