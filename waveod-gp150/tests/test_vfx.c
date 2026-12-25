/*
 * The GP-150's slots for installed effects (engine/gp150/vfx.c), on a flash of its own: what is refused and with which
 * status, effects whole and in parts, what the computer is told, a write cut by the power.
 */
#include "platform/flash.h"
#include "fw/bytes.h"
#include "fw/crc32.h"
#include "platform/safety.h"
#include "test.h"
#include <string.h>

const uint8_t *vfx_test_ptr(uint32_t at, uint32_t len);
int vfx_test_erase(uint32_t at);
int vfx_test_program(uint32_t at, const void *data, uint32_t len);
#define flash_ptr           vfx_test_ptr
#define flash_erase_sector  vfx_test_erase
#define flash_program       vfx_test_program
#define safety_feed()       ((void)0)
const uint8_t *fx_entry(int menu, int index, int *count, int *installed)    /* vfx_describe's catalog: none here */
{
    (void)menu, (void)index, *count = *installed = 0;
    return 0;
}
#include "engine/gp150/vfx.c"

static uint8_t chip[VFX_SLOTS * VFX_SLOT];
static int ops_left = -1;               /* until the power goes; -1 = it does not */

const uint8_t *vfx_test_ptr(uint32_t at, uint32_t len)
{
    return at >= VFX_AT && at + len <= VFX_END ? chip + (at - VFX_AT) : 0;
}

int vfx_test_erase(uint32_t at)
{
    if (!ops_left)
        return -1;
    ops_left -= ops_left > 0;
    memset(chip + (at - VFX_AT), 0xff, FLASH_SECTOR_SIZE);
    return 0;
}

int vfx_test_program(uint32_t at, const void *data, uint32_t len)
{
    const uint8_t *p = data;
    for (uint32_t i = 0; i < len; i++) {
        if (i % FLASH_PAGE_SIZE == 0) {
            if (!ops_left)
                return -1;
            ops_left -= ops_left > 0;
        }
        chip[at - VFX_AT + i] &= p[i];
    }
    return 0;
}

static void sign(uint8_t *c, uint32_t n)
{
    put32le(c + 12, 0);
    put32le(c + 12, crc32(0, c, n));
}

/* a container of a drive (block 3) with one knob and `code` bytes of code */
static uint32_t build(uint8_t *c, uint32_t id, uint32_t code)
{
    uint32_t code_at = 0x34 + 0x18 + 24 + 16, n = 64 + code_at + code;
    uint8_t *e = c + 64;
    float knob[4] = { 0.0f, 100.0f, 1.0f, 50.0f };
    memset(c, 0, n);
    memcpy(c, "VFX", 4);
    put16le(c + 4, 5);
    put16le(c + 6, 64);
    put32le(c + 8, n);
    memcpy(c + 16, "gp150", 5);
    put16le(c + 32, 1);
    c[34] = 3;
    put32le(c + 36, id);
    memcpy(c + 40, "@Test", 5);
    put32le(e + 4, n - 64);
    put32le(e + 8, code_at);
    put32le(e + 12, code);
    put32le(e + 16, 0x34);
    put32le(e + 0x18, 0x44200);
    put32le(e + 0x1c, 0x44201);
    put32le(e + 0x20, 0x44205);
    put32le(e + 0x24, 0xffaa55aa);
    put32le(e + 0x34, id);
    put32le(e + 0x38, 0x64);            /* the texts are after the knob */
    put32le(e + 0x3c, 0x6a);
    put16le(e + 0x44, 7);
    put16le(e + 0x46, 1);
    put32le(e + 0x48, 0x4c);
    put32le(e + 0x4c, 0x6f);
    memcpy(e + 0x50, knob, 16);
    memcpy(e + 0x64, "@Test\0Fuzz\0Amt", 15);
    for (uint32_t i = 0; i < code; i++)
        e[code_at + i] = (uint8_t)(i * 7 + id);
    sign(c, n);
    return n;
}

static uint32_t cut(uint8_t *p, const uint8_t *c, uint32_t at, uint32_t n, int index, int count)
{
    memset(p, 0, 80);
    memcpy(p, c, 64);
    memcpy(p, "VFXP", 4);
    put16le(p + 4, 1);
    put16le(p + 6, 80);
    put32le(p + 8, 80 + n);
    p[64] = (uint8_t)index;
    p[65] = (uint8_t)count;
    memcpy(p + 68, c + 8, 4);
    memcpy(p + 72, c + 12, 4);
    memcpy(p + 80, c + at, n);
    sign(p, 80 + n);
    return 80 + n;
}

static void refused(void)
{
    static uint8_t c[0x5000], bad[0x5000];
    uint32_t n = build(c, 0x7f000001, 400);
    CHECK(vfx_write(0, c, (int)n) == VFX_NO_SLOT && vfx_write(151, c, (int)n) == VFX_NO_SLOT, "slots 1 to 150");
    CHECK(vfx_write(1, c, 3) == VFX_FORMAT && vfx_write(1, c, -4) == VFX_FORMAT && vfx_write(1, c, (int)n - 4) == VFX_FORMAT,
          "cut short");
    static const struct { int at, value, status; const char *what; } wrong[] = {
        { 4, 3, VFX_FORMAT, "an older container" }, { 20, '9', VFX_TARGET, "another pedal" },
        { 32, 2, VFX_TARGET, "another ABI" }, { 34, 9, VFX_BLOCK, "no such block" }, { 34, 4, VFX_RECORD, "code of another block" },
        { 36, 2, VFX_RECORD, "identifier of the header only" }, { 64 + 0x1d, 0x80, VFX_RECORD, "Init outside the code" },
        { 64 + 0x46, 16, VFX_RECORD, "more knobs than there are" }, { 64 + 0x39, 0x40, VFX_RECORD, "name outside" },
        { 64 + 0x0d, 0x70, VFX_RECORD, "code past the end" }, { 64 + 0x5b, 0x80, VFX_RECORD, "a step of -0" },
        { 64 + 0x4c + 20, 15, VFX_RECORD, "a place no module reads" },
    };
    for (unsigned i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        memcpy(bad, c, n);
        bad[wrong[i].at] = (uint8_t)wrong[i].value;
        if (wrong[i].at == 64 + 0x5b)
            memset(bad + 64 + 0x58, 0, 3);
        CHECK(vfx_write(1, bad, (int)n) == VFX_CRC || wrong[i].status == VFX_FORMAT, "changed: CRC");
        sign(bad, n);
        CHECK(vfx_write(1, bad, (int)n) == wrong[i].status, "%s", wrong[i].what);
    }
    n = build(bad, 1, 8000);
    CHECK(vfx_write(1, bad, (int)n) == VFX_TOO_LARGE, "more than a slot");
    for (unsigned i = 0; i < sizeof chip; i++)
        if (chip[i] != 0xff) {
            CHECK(0, "nothing written by what is refused");
            break;
        }
}

static void installed(void)
{
    static uint8_t c[0x5000], info[VFX_INFO], about[VFX_ABOUT], p[3][VFX_ROOM];
    int menu;
    uint32_t n = build(c, 0x7f000001, 7000);
    CHECK(vfx_write(7, c, (int)n) == VFX_STORED && !memcmp(chip + 6 * VFX_SLOT, c, n), "written whole");
    CHECK(vfx_count() == 0, "listed at the next start only");
    CHECK(vfx_write(9, c, (int)n) == VFX_STORED, "the same in another slot");
    vfx_init(1);
    CHECK(vfx_count() == 1 && !memcmp(vfx_entry(0, &menu), c + 64, n - 64) && menu == 2, "one effect, a drive");
    vfx_info(info);
    CHECK(rd16(info) == 1 && rd16(info + 20) == 150 && rd16(info + 22) == 8 && !strcmp((char *)info + 4, "gp150"), "the pedal");
    const uint8_t *s = info + 24 + 40 * 6;
    CHECK(rd16(s) == 7 && rd16(s + 2) == 0 && rd32(s + 4) == 7980 && rd32(s + 8) == 0x7f000001 && s[12] == 3 &&
          !strcmp((char *)s + 16, "@Test"), "slot 7");
    CHECK(rd16(s - 40) == 6 && rd16(s - 38) == 1, "slot 6 empty");
    int len = vfx_about(vfx_entry(0, &menu), 3, about);
    CHECK(len == 8 + 6 + 5 + 4 + 22 && rd32(about) == 0x7f000001 && about[4] == 3 && about[5] == 7 && about[6] == 1 &&
          !strcmp((char *)about + 8, "@Test") && !strcmp((char *)about + 14, "Fuzz") && !strcmp((char *)about + 19, "Amt") &&
          rdf32(about + 27) == 100.0f && about[44 - 1] == 0, "described");

    /* in three parts, out of order */
    n = build(c, 0x7f000002, 18000);
    uint32_t len0 = cut(p[0], c, 0, 7900, 0, 3), len1 = cut(p[1], c, 7900, 7900, 1, 3),
             len2 = cut(p[2], c, 15800, n - 15800, 2, 3);
    CHECK(vfx_write(150, p[0], (int)len0) == VFX_STORED && vfx_write(2, p[2], (int)len2) == VFX_STORED, "two parts");
    vfx_init(1);
    CHECK(vfx_count() == 1, "not whole yet");
    CHECK(vfx_write(40, p[1], (int)len1) == VFX_STORED, "the third");
    vfx_init(1);
    CHECK(vfx_count() == 2 && !memcmp(vfx_entry(1, &menu), c + 64, n - 64), "put together");
    CHECK(((uintptr_t)vfx_entry(1, &menu) & 3u) == 0, "aligned");
    vfx_info(info);
    s = info + 24 + 40 * 39;
    CHECK(rd16(s + 2) == 2 && s[13] == 2 && s[14] == 3 && rd32(s + 8) == 0x7f000002, "slot 40 has part 2 of 3");
    build(c, 0x7f000003, 400);
    CHECK(vfx_write(40, c, (int)rd32(c + 8)) == VFX_STORED, "something else over a part");
    vfx_init(1);
    CHECK(vfx_count() == 2, "the one in parts is gone, the new one there");

    /* the same effect again, another content: listed with no start, as the newer version of the first */
    int first = -1;
    for (int i = 0; i < vfx_count(); i++)
        if (rd32(vfx_entry(i, &menu) + 0x34) == 0x7f000001)
            first = i;
    CHECK(first >= 0, "the first is listed");
    const uint8_t *before = vfx_entry(first, &menu);
    uint8_t keep0[6000];
    memcpy(keep0, before, sizeof keep0);
    n = build(c, 0x7f000001, 6000);
    CHECK(vfx_write(7, c, (int)n) == VFX_STORED, "installed again, in its slot");
    vfx_refresh();
    CHECK(vfx_count() == 3 && vfx_older(2) == first && vfx_older(first) < 0, "listed as a newer version");
    CHECK(!memcmp(vfx_entry(2, &menu), c + 64, n - 64) && menu == 2, "with the new content");
    CHECK(vfx_entry(first, &menu) == before && !memcmp(before, keep0, 6000), "the older one is as it was");
    vfx_refresh();
    CHECK(vfx_count() == 3, "nothing new: nothing added (the slot 9 holds the old content too)");
    n = build(c, 0x7f000001, 5000);
    CHECK(vfx_write(7, c, (int)n) == VFX_STORED, "and once more");
    vfx_refresh();
    CHECK(vfx_count() == 4 && vfx_older(3) == 2, "a version of the version");
}

static void power_cuts(void)
{
    static uint8_t old[0x2000], c[0x2000];
    uint32_t n = build(old, 0x7f000010, 5000), m = build(c, 0x7f000011, 6000);
    int bad = 0, cuts = 0, done = 0;
    for (; !done && cuts < 100; cuts++) {
        memset(chip, 0xff, sizeof chip);
        ops_left = -1;
        vfx_write(1, old, (int)n);
        ops_left = cuts;
        done = vfx_write(1, c, (int)m) == VFX_STORED;
        ops_left = -1;
        vfx_init(1);
        int menu, count = vfx_count();
        uint32_t id = count ? rd32(vfx_entry(0, &menu) + 0x34) : 0;
        bad += done ? id != 0x7f000011 : cuts ? count || kinds[0] != EMPTY : id != 0x7f000010;
    }
    CHECK(done && !bad, "a write cut anywhere leaves the old one (nothing done yet), an empty slot, or the new one");
}

void test_vfx(void)
{
    memset(chip, 0xff, sizeof chip);
    vfx_init(1);
    CHECK(vfx_count() == 0, "an erased chip");
    refused();
    installed();
    vfx_init(0);
    CHECK(vfx_count() == 0 && kinds[6] == WHOLE, "asked to take none: the slots are read all the same");
    power_cuts();
    memset(chip, 0x5a, sizeof chip);
    vfx_init(1);
    static uint8_t info[VFX_INFO];
    vfx_info(info);
    CHECK(vfx_count() == 0 && rd16(info + 26) == 0 && rd32(info + 32) == 0, "other data: occupied, no effect");
}
