/* See vfx.h. */
#include "engine/gp150/vfx.h"
#include "engine/gp150/fx.h"
#include <string.h>
#include "engine/gp150/windows.h"
#include "fw/bytes.h"
#include "fw/crc32.h"
#include "platform/flash.h"
#include "platform/safety.h"

#ifdef WAVEOD_HOST
#define COPIES _Alignas(8)
#else
#define COPIES __attribute__((section(".vfx_bss"), aligned(32)))
#endif

/* waveod's native build (VFX_NATIVE, the tvbox's wavebox): the containers are those of the target vfx-arm64, whose record
   platform/linux/a64load.c reads; the slots, the parts and the commands are the same */
#if defined(VFX_NATIVE) && defined(__x86_64__)
#define TARGET_ID   "vfx-x86_64"       /* waveod-desktop */
#elif defined(VFX_NATIVE)
#define TARGET_ID   "vfx-arm64"
#else
#define TARGET_ID   "gp150"
#endif

#define HEADER      64u
#define PART_HEADER 80u
#define META        0x34u
#define MAX_KNOBS   15u

/* a container's fields, and those of a part after them */
enum { H_VERSION = 4, H_HEADER = 6, H_TOTAL = 8, H_CRC = 12, H_TARGET = 16, H_ABI = 32, H_BLOCK = 34, H_FLAGS = 35,
       H_ID = 36, H_NAME = 40, P_INDEX = 64, P_COUNT = 65, P_WHOLE = 68, P_WHOLE_CRC = 72 };

enum kind { EMPTY, OTHER, WHOLE, PART };

static COPIES uint8_t copies[VFX_SLOTS * VFX_ROOM];
static uint32_t used;
static uint8_t kinds[VFX_SLOTS];
static struct { uint32_t at, crc; uint8_t menu; int16_t older; } effects[VFX_SLOTS];   /* crc: of the container as installed */
static int neffects;
static int replacing;                   /* vfx_refresh: an installed effect may be given a newer version */

/* gate, pre, wah, drive, amp, eq, mod, delay, reverb */
static const uint8_t menus[VFX_BLOCKS] = { 5, 0, 1, 2, 4, 7, 8, 9, 10 };

int vfx_menu(int block) { return block >= 0 && block < VFX_BLOCKS ? menus[block] : -1; }

/* of a container or part, its own field taken as zero */
static uint32_t crc_of(const uint8_t *p, uint32_t n)
{
    static const uint8_t zero[4];
    return crc32(crc32(crc32(0, p, H_CRC), zero, 4), p + H_CRC + 4, n - H_CRC - 4);
}

static int text_ok(const uint8_t *e, uint32_t at, uint32_t end)
{
    while (at < end && e[at])
        at++;
    return at < end;
}

/* a library entry of `len` bytes that fx.c can load without looking at it again */
#ifndef VFX_NATIVE
static int record_ok(const uint8_t *e, uint32_t len, uint32_t id, const struct window *w)
{
    if (len < META + 0x18u || rd32(e + 4) != len || rd32(e + 0x10) != META || rd32(e + 0x24) != 0xffaa55aau ||
        rd32(e + META) != id || rd32(e + 0x18) != w->code)
        return 0;
    uint32_t code_at = rd32(e + 8), code = rd32(e + 12), init = rd32(e + 0x1c), process = rd32(e + 0x20);
    if ((code_at & 3u) || code_at < META + 0x18u || code_at > len || code > len - code_at || code > w->code_cap ||
        len - code_at - code > w->sram_size || !(init & 1u) || !(process & 1u) || init - w->code >= code ||
        process - w->code >= code)
        return 0;
    uint32_t n = rd16(e + META + 0x12), at = rd32(e + META + 0x14);
    if (n > MAX_KNOBS || (at & 3u) || at > code_at || 24u * n > code_at - at ||
        !text_ok(e, rd32(e + META + 4), code_at) || !text_ok(e, rd32(e + META + 8), code_at))
        return 0;
    for (const uint8_t *p = e + at; n--; p += 24) {
        float min = rdf32(p + 4), max = rdf32(p + 8), step = rdf32(p + 12), start = rdf32(p + 16);
        if (!text_ok(e, rd32(p), code_at) || p[20] >= MAX_KNOBS || !(min > -1e6f && max < 1e6f && min <= max) ||
            !(step > 0.0f && (max - min) / step < 1e6f) || !(start >= min && start <= max))
            return 0;
    }
    return 1;
}
#endif

#if defined(VFX_NATIVE) && !defined(__x86_64__)
/* a container (or part) of the target gp150, kept as it came and converted by keep() */
static int is_gp150(const uint8_t *c) { static const uint8_t t[16] = "gp150"; return !memcmp(c + H_TARGET, t, sizeof t); }
static uint8_t converted[256 * 1024];
#elif defined(VFX_NATIVE)
#define is_gp150(c) 0                   /* no converter of the GP-150's modules for x86-64 */
static uint8_t converted[8];
#else
#define is_gp150(c) 0
#endif

/* what a container and a part have in common */
static int head_check(const uint8_t *c, uint32_t n, uint32_t room, const char *magic, uint32_t version, uint32_t header)
{
    static const uint8_t target[16] = TARGET_ID;
    if (n < header || memcmp(c, magic, 4) || rd16(c + H_VERSION) != version || rd16(c + H_HEADER) < header ||
        (rd16(c + H_HEADER) & 3u) || rd16(c + H_HEADER) >= n || rd32(c + H_TOTAL) != n || (n & 3u))
        return VFX_FORMAT;
    if (n > room)
        return VFX_TOO_LARGE;
    if (crc_of(c, n) != rd32(c + H_CRC))
        return VFX_CRC;
    if ((memcmp(c + H_TARGET, target, sizeof target) && !is_gp150(c)) || rd16(c + H_ABI) != 1)
        return VFX_TARGET;
    return c[H_BLOCK] < VFX_BLOCKS && !c[H_FLAGS] ? VFX_STORED : VFX_BLOCK;
}

static int whole_check(const uint8_t *c, uint32_t n, uint32_t room)
{
    int status = head_check(c, n, room, "VFX", 5, HEADER);
    uint32_t header = n < HEADER ? 0 : rd16(c + H_HEADER);
#ifdef VFX_NATIVE
    if (!status && !is_gp150(c) && !vfx_native_check(c + header, n - header, rd32(c + H_ID), c[H_BLOCK]))
        return VFX_RECORD;
#else
    if (!status && !record_ok(c + header, n - header, rd32(c + H_ID), &window[menus[c[H_BLOCK]]]))
        return VFX_RECORD;
#endif
    return status;
}

static int part_check(const uint8_t *c, uint32_t n, uint32_t room)
{
    int status = head_check(c, n, room, "VFXP", 1, PART_HEADER);
    if (status)
        return status;
    uint32_t whole = rd32(c + P_WHOLE);
    if (c[P_COUNT] < 2 || c[P_COUNT] > VFX_PARTS || c[P_INDEX] >= c[P_COUNT] || (whole & 3u) || whole < HEADER)
        return VFX_FORMAT;
    return whole > VFX_WHOLE || n - rd16(c + H_HEADER) > whole ? VFX_TOO_LARGE : VFX_STORED;
}

static int check(const uint8_t *c, uint32_t n)
{
    return n >= 4 && !memcmp(c, "VFXP", 4) ? part_check(c, n, VFX_ROOM) : whole_check(c, n, VFX_ROOM);
}

static const uint8_t *slot_at(int slot) { return flash_ptr(VFX_AT + VFX_SLOT * (uint32_t)(slot - 1), VFX_SLOT); }

static enum kind look(int slot)
{
    const uint8_t *p = slot_at(slot);
    uint32_t n = p ? rd32(p + H_TOTAL) : 0;
    if (!p || rd32(p) == 0xffffffffu)
        return EMPTY;
    if (n < HEADER || n > VFX_ROOM || check(p, n))
        return OTHER;
    return p[3] == 'P' ? PART : WHOLE;
}

/* a container already in `copies`, after those kept: kept too unless there is one like it. While `replacing`, one with the
   identifier of a kept effect but another content is kept as its newer version (the older stays put: a block may run it) */
static void keep(uint32_t n)
{
    const uint8_t *c = copies + used;
    uint8_t menu = menus[c[H_BLOCK]];
    uint32_t crc = rd32(c + H_CRC);
    int older = -1;
    for (int i = 0; i < neffects; i++)
        if (effects[i].menu == menu && rd32(copies + effects[i].at + META) == rd32(c + H_ID)) {
            if (!replacing || effects[i].crc == crc)
                return;
            older = i;
        }
    if (neffects >= VFX_SLOTS)
        return;
#ifdef VFX_NATIVE
    if (is_gp150(c)) {
        n = vfx_native_convert(c, n, converted, sizeof converted);
        if (!n || n > sizeof copies - used)
            return;
        memcpy(copies + used, converted, n);
    }
#endif
    effects[neffects].crc = crc;
    effects[neffects].older = (int16_t)older;
    effects[neffects].at = used + rd16(c + H_HEADER);
    effects[neffects++].menu = menu;
    used += (n + 7u) & ~7u;
}

/* the parts of one effect: same identifier, block, count and whole */
static int same_whole(const uint8_t *a, const uint8_t *b)
{
    return a[P_COUNT] == b[P_COUNT] && a[H_BLOCK] == b[H_BLOCK] && rd32(a + H_ID) == rd32(b + H_ID) &&
           rd32(a + P_WHOLE) == rd32(b + P_WHOLE) && rd32(a + P_WHOLE_CRC) == rd32(b + P_WHOLE_CRC);
}

/* the effect whose first part is in `slot`, put together at the end of `copies` */
static void join(int slot)
{
    const uint8_t *first = slot_at(slot);
    uint32_t size = rd32(first + P_WHOLE), n = 0;
    if (size > sizeof copies - used)
        return;
    for (int k = 0; k < first[P_COUNT]; k++) {
        const uint8_t *part = 0;
        for (int s = 1; s <= VFX_SLOTS && !part; s++)
            if (kinds[s - 1] == PART && slot_at(s)[P_INDEX] == k && same_whole(slot_at(s), first))
                part = slot_at(s);
        if (!part)
            return;
        uint32_t header = rd16(part + H_HEADER), len = rd32(part + H_TOTAL) - header;
        if (len > size - n)
            return;
        memcpy(copies + used + n, part + header, len);
        n += len;
    }
    const uint8_t *c = copies + used;
    if (n == size && !whole_check(c, n, VFX_WHOLE) && rd32(c + H_CRC) == rd32(first + P_WHOLE_CRC))
        keep(n);
}

/* the slots as they are now: those seen before stay where they are in `copies`, what is new goes after them */
static void scan(int load)
{
    for (int s = 1; s <= VFX_SLOTS; s++) {
        kinds[s - 1] = (uint8_t)look(s);
        safety_feed();
    }
    for (int s = 1; load && s <= VFX_SLOTS; s++) {
        const uint8_t *p = slot_at(s);
        uint32_t n = kinds[s - 1] == WHOLE ? rd32(p + H_TOTAL) : 0;
        if (n && n <= sizeof copies - used) {
            memcpy(copies + used, p, n);
            keep(n);
        } else if (kinds[s - 1] == PART && p[P_INDEX] == 0) {
            join(s);
        }
        safety_feed();
    }
}

void vfx_init(int load)
{
    used = 0;
    neffects = 0;
    replacing = 0;
    scan(load);
}

void vfx_refresh(void)
{
    replacing = 1;
    scan(1);
    replacing = 0;
}

int vfx_older(int i) { return effects[i].older; }

int vfx_count(void) { return neffects; }

const uint8_t *vfx_entry(int i, int *menu)
{
    *menu = effects[i].menu;
    return copies + effects[i].at;
}

/* the first page goes last: a write cut short leaves an empty slot */
int vfx_write(int slot, const uint8_t *c, int len)
{
    if (slot < 1 || slot > VFX_SLOTS)
        return VFX_NO_SLOT;
    uint32_t at = VFX_AT + VFX_SLOT * (uint32_t)(slot - 1), n = len < 0 ? 0 : (uint32_t)len;
    int status = check(c, n);
    if (status)
        return status;
    uint32_t page = n < FLASH_PAGE_SIZE ? n : FLASH_PAGE_SIZE;
    status = VFX_STORED;
    for (uint32_t s = 0; s < VFX_SLOT && !status; s += FLASH_SECTOR_SIZE)
        status = flash_erase_sector(at + s) ? VFX_FAILED : VFX_STORED;
    if (!status && ((n > page && flash_program(at + page, c + page, n - page)) || flash_program(at, c, page)))
        status = VFX_FAILED;
    kinds[slot - 1] = (uint8_t)look(slot);
    return status;
}

void vfx_info(uint8_t out[VFX_INFO])
{
    memset(out, 0, VFX_INFO);
    put16le(out, 1);                    /* the protocol's version */
    put16le(out + 2, 1);                /* ABI */
    memcpy(out + 4, TARGET_ID, sizeof TARGET_ID - 1);
    put16le(out + 20, VFX_SLOTS);
    put16le(out + 22, VFX_PARTS);
    uint8_t *o = out + 24;
    for (int s = 1; s <= VFX_SLOTS; s++, o += 40) {
        const uint8_t *p = slot_at(s);
        enum kind k = (enum kind)kinds[s - 1];
        put16le(o, (uint16_t)s);
        put16le(o + 2, k == EMPTY ? 1 : k == PART ? 2 : 0);
        put32le(o + 4, VFX_ROOM);
        if (k != WHOLE && k != PART)
            continue;
        memcpy(o + 8, p + H_ID, 4);
        o[12] = p[H_BLOCK];
        if (k == PART) {
            o[13] = (uint8_t)(p[P_INDEX] + 1);
            o[14] = p[P_COUNT];
        }
        for (int i = 0; i < 23 && p[H_NAME + i]; i++)
            o[16 + i] = p[H_NAME + i];
    }
}

/* up to `max` characters of a text of the entry, without the spaces at its end, and a zero */
static uint8_t *put_text(uint8_t *o, const uint8_t *text, int max)
{
    int n = 0;
    while (n < max && text[n])
        n++;
    while (n && text[n - 1] == ' ')
        n--;
    memcpy(o, text, (size_t)n);
    o[n] = 0;
    return o + n + 1;
}

/* the specification's unit of a record's display code: 1 %, 2 dB, 3 ms, 4 Hz, 8 s */
static uint8_t unit_of(uint8_t code)
{
    static const uint8_t units[][2] = { { 163, 1 }, { 30, 1 }, { 39, 2 }, { 57, 2 }, { 25, 3 }, { 63, 3 }, { 115, 3 }, { 34, 4 },
                                        { 35, 4 }, { 106, 4 }, { 22, 4 }, { 23, 4 }, { 183, 8 } };
    for (unsigned i = 0; i < sizeof units / sizeof units[0]; i++)
        if (units[i][0] == code)
            return units[i][1];
    return 0;
}

int vfx_about(const uint8_t *e, int block, uint8_t out[VFX_ABOUT])
{
    uint32_t cost = rd16(e + META + 0x10), n = rd16(e + META + 0x12);
    uint8_t *o = out;
    if (n > MAX_KNOBS)
        n = MAX_KNOBS;
    memcpy(o, e + META, 4);
    o[4] = (uint8_t)block;
    o[5] = (uint8_t)(cost > 100 ? 100 : cost);
    o[6] = (uint8_t)n;
    o[7] = 0;
    o = put_text(o + 8, e + rd32(e + META + 4), 23);
    o = put_text(o, e + rd32(e + META + 8), 11);
    const uint8_t *p = e + rd32(e + META + 0x14);
    for (uint32_t i = 0; i < n; i++, p += 24) {
        int synced = p[22] >> 4 == 1 && (p[22] & 15u) < n;     /* fx.c, "tempo sync" */
        o = put_text(o, e + rd32(p), 23);
        memcpy(o, p + 4, 17);           /* min, max, step, default, position */
        o[17] = unit_of(p[23]);
        o[18] = (uint8_t)((synced ? 1 : 0) | (p[23] ? 0 : 2));
        o[19] = synced ? p[22] & 15u : 0xffu;
        o[20] = o[21] = 0;              /* no suffix, no names of options: the record has none */
        o += 22;
    }
    return (int)(o - out);
}

/* the body of the answer to 0x1004 (an effect of a block's list), as the box and the Suite give it: its length; `p` has room for 8 + VFX_ABOUT */
int vfx_describe(uint8_t *p, uint32_t block, uint32_t index)
{
    int count = 0, installed = 0, menu = vfx_menu((int)block), n = 8;
#ifdef WAVEOD_LINUX
    if (block == VFX_BLOCKS)                    /* one more: CAB, for the user IRs (platform/linux/ir.c) */
        menu = 6;
#endif
#ifdef WAVEOD_A64
    if (block == VFX_BLOCKS)                    /* no list of this box is built into the panel: CAB, */
        menu = 6;
    if (block == VFX_BLOCKS + 1)                /* and VOL too */
        menu = 11;
#endif
    memset(p, 0, 8 + VFX_ABOUT);
    const uint8_t *entry = menu < 0 ? 0 : fx_entry(menu, (int)index, &count, &installed);
    p[0] = (uint8_t)block;
    p[2] = (uint8_t)index, p[3] = (uint8_t)(index >> 8);
    p[4] = (uint8_t)count, p[5] = (uint8_t)((uint32_t)count >> 8);
    if (entry) {
        p[1] = (uint8_t)installed;
        n += vfx_about(entry, (int)block, p + 8);
    }
#ifdef WAVEOD_A64
    p[1] = (uint8_t)(installed | 2);            /* bit 1: these lists are the whole catalogue */
#endif
    return n;
}
