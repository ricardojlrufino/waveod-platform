/*
 * The pedal's 8 MB flash as a file (platform/flash.h), so that the presets, settings, user IRs and captures are stored
 * by waveod's own code. The factory's areas hold nothing of the factory's: an effect library with just the entries the
 * engine's blocks of Cab, User IR and Clone need (their knobs), and an IR directory with no cabinets, both written here.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "desktop.h"
#include "media.h"
#include "engine/cabir.h"
#include "fw/flash_map.h"
#include "fw/ir_store.h"
#include "fw/library.h"
#include "platform/flash.h"

#ifndef O_BINARY
#define O_BINARY 0              /* Windows': the bytes as they are */
#endif

#define IR_AREA (FLASH_USER_IR_FS - FLASH_IR_LIBRARY)   /* the factory's cabinets and their directory */

int ext_rate = 48000;

static uint8_t image[FLASH_SIZE];
static int fd = -1;

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
static void putf(uint8_t *p, float v) { uint32_t u; memcpy(&u, &v, 4); put32(p, u); }

struct knob { const char *name; float min, max, def; uint8_t knob; };

/* a library entry (fw/library.c lib_entry) with no module: its size */
static uint32_t entry(uint8_t *e, uint32_t id, const char *name, const struct knob *k, int n)
{
    uint8_t *strings = e + 24 + 24 * n;
    unsigned at = 0;
    memset(e, 0, 24 + 24 * (size_t)n);
    put32(e + 8, id);
    put32(e + 12, 0xffffffffu);                 /* no default cab */
    e[16] = (uint8_t)n;
    put16(e + 20, at);
    at += (unsigned)sprintf((char *)strings + at, "%s", name) + 1;
    put16(e + 22, at);
    strings[at++] = 0;                          /* the category: none */
    for (int i = 0; i < n; i++) {
        uint8_t *p = e + 24 + 24 * i;
        put16(p, 0xffff);
        put16(p + 2, at);
        at += (unsigned)sprintf((char *)strings + at, "%s", k[i].name) + 1;
        putf(p + 4, k[i].min);
        putf(p + 8, k[i].max);
        putf(p + 12, 1.0f);
        putf(p + 16, k[i].def);
        p[20] = k[i].knob;
    }
    uint32_t total = (24 + 24 * (uint32_t)n + at + 3u) & ~3u;
    put32(e, total);
    put32(e + 4, total);                        /* the module would follow */
    return total;
}

static void library(uint8_t *lib)
{
    static const struct knob cab[] = {
        { "Volume", 0, 100, 50, CABIR_KNOB_VOLUME },
        { "Low Cut", 19, 500, 19, CABIR_KNOB_LOW_CUT },             /* 19 and 20001: off */
        { "High Cut", 1000, 20001, 20001, CABIR_KNOB_HIGH_CUT } };
    static const struct knob clone[] = {                            /* the order of engine/nam_block.c */
        { "Gain", 0, 100, 50, 0 }, { "Volume", 0, 100, 50, 1 }, { "Bass", 0, 100, 50, 2 },
        { "Middle", 0, 100, 50, 3 }, { "Treble", 0, 100, 50, 4 } };
    uint32_t at = 0x18 + 4 * LIB_MAX_MENUS;
    for (int m = 0; m < LIB_MAX_MENUS; m++) {
        int special = m == MENU_CAB || m == MENU_IR || m == MENU_CLONE;
        put32(lib + 0x18 + 4 * m, at);
        put32(lib + at, (uint32_t)special);
        at += 4;
        if (!special)
            continue;
        put32(lib + at, at + 4);
        at += 4;
        at += m == MENU_CLONE ? entry(lib + at, 0x0F000000u, "Clone", clone, 5)
                              : entry(lib + at, (uint32_t)m << 24, m == MENU_CAB ? "Cab" : "User IR", cab, 3);
    }
    memset(lib, 0, 0x18);
    put32(lib + 0x04, 0x18 + 4 * LIB_MAX_MENUS);
    put32(lib + 0x0c, at);
    put32(lib + 0x14, LIB_MAX_MENUS);
}

/* fw/ir_store.c: the header, then the 20 user IRs' and the 10 Clone slots' entries (no factory cabinet before them) */
static uint32_t block_size(void) { return (uint32_t)IR_SAMPLES * 4u < 0x1000u ? 0x1000u : (uint32_t)IR_SAMPLES * 4u; }

/* the block size also says which rate the store is of: 0x2000 = 48 kHz */
static void ir_directory(uint8_t *d)
{
    memset(d, 0, 0x10 + 0x48 * (IR_USER_COUNT + IR_CLONE_COUNT));
    put16(d, 0x5AA5);
    put16(d + 4, block_size());
    d[0x0a] = IR_USER_COUNT + IR_CLONE_COUNT;
    for (int i = 0; i < IR_USER_COUNT + IR_CLONE_COUNT; i++) {
        uint8_t *e = d + 0x10 + 0x48 * i;
        int user = i < IR_USER_COUNT;
        put16(e, (unsigned)i);
        put32(e + 4, user ? 0x0A000000u + (uint32_t)i : IR_CLONE_ID(i - IR_USER_COUNT));
        snprintf((char *)e + 8, IR_NAME_LEN, user ? "User IR %d" : "Clone %d", (user ? i : i - IR_USER_COUNT) + 1);
    }
}

static int keep(uint32_t offset, uint32_t len);

int desktop_flash_open(const char *path, int rate)
{
    struct stat st;
    fd = open(path, O_RDWR | O_CREAT | O_BINARY, 0644);
    if (fd < 0 || fstat(fd, &st)) {
        perror(path);
        return -1;
    }
    memset(image, 0xff, sizeof image);
    if (st.st_size == 0) {
        if (pwrite(fd, image, sizeof image, 0) != (ssize_t)sizeof image) {
            perror(path);
            return -1;
        }
    } else if (st.st_size != (off_t)sizeof image || pread(fd, image, sizeof image, 0) != (ssize_t)sizeof image) {
        fprintf(stderr, "%s: not a waveod-desktop store\n", path);
        return -1;
    }
    library(image + FLASH_LIBRARY);
    const uint8_t *d = image + FLASH_IR_LIBRARY;
    int made = d[0] == 0xA5 && d[1] == 0x5A;
    int of = st.st_size == 0 ? (rate ? rate : 48000) : made && d[4] == 0x00 && d[5] == 0x20 ? 48000 : 44100;
    if (rate && rate != of) {
        fprintf(stderr, "%s: a store of %d Hz; another rate takes another --store\n", path, of);
        return -1;
    }
    ext_rate = of;
    /* the directory of the Matribox's cabinets, once imported, stays (44.1 kHz); at 48 kHz the cabinets are a
       folder's (media.c), and a store that once held them lets them go */
    if (!made || d[0x0a] <= IR_USER_COUNT + IR_CLONE_COUNT || (of == 48000 && d[0x0a] != IR_USER_COUNT + IR_CLONE_COUNT)) {
        ir_directory(image + FLASH_IR_LIBRARY);
        /* kept, for the next start to know the rate */
        if (of == 48000 && keep(FLASH_IR_LIBRARY, 0x10 + 0x48 * (IR_USER_COUNT + IR_CLONE_COUNT)))
            return -1;
    }
    return 0;
}

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* one section of the original's firmware (FRMW container: offset and length of each at 0x30), whole, into `to`; it
   begins with 0xA5 0x5A; returns its length, 0 = not there */
static uint32_t section(FILE *f, int n, uint8_t *to, uint32_t room)
{
    uint8_t head[0x50];
    if (fseek(f, 0, SEEK_SET) || fread(head, 1, sizeof head, f) != sizeof head || memcmp(head, "FRMW", 4))
        return 0;
    uint32_t off = le32(head + 0x30 + 8 * n), len = le32(head + 0x34 + 8 * n);
    if (len < 0x500 || len > room || fseek(f, 0x30 + (long)off, SEEK_SET) || fread(to, 1, len, f) != len)
        return 0;
    return to[0] == 0xA5 && to[1] == 0x5A ? len : 0;
}

/* the factory presets (section 3) and cabinets (section 2) of the original's firmware: the store keeps both; a preset
   shows in every place that has none of its own */
int desktop_flash_factory(const char *path)
{
    static uint8_t bank[FLASH_LIBRARY - FLASH_FACTORY_BANK], cabs[IR_AREA];
    if (ext_rate != 44100) {
        fprintf(stderr, "--factory: the Matribox's presets take a store of 44100 Hz (--rate 44100, a new --store)\n");
        return -1;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return -1;
    }
    memset(bank, 0xff, sizeof bank);
    memset(cabs, 0xff, sizeof cabs);
    int ok = section(f, 3, bank, sizeof bank) && section(f, 2, cabs, sizeof cabs);
    fclose(f);
    if (!ok) {
        fprintf(stderr, "%s: no factory presets and cabinets in it (the original's firmware file is needed)\n", path);
        return -1;
    }
    memcpy(image + FLASH_FACTORY_BANK, bank, sizeof bank);
    memcpy(image + FLASH_IR_LIBRARY, cabs, sizeof cabs);
    return keep(FLASH_FACTORY_BANK, sizeof bank) || keep(FLASH_IR_LIBRARY, sizeof cabs);
}

const uint8_t *flash_ptr(uint32_t offset, uint32_t len)
{
    if (offset >= MEDIA_BASE)                   /* a file of the folders (media.c) */
        return media_ptr(offset, len);
    return offset > FLASH_SIZE || len > FLASH_SIZE - offset ? 0 : image + offset;
}

uint32_t flash_device_addr(uint32_t offset) { return 0x60000000u + offset; }

static int keep(uint32_t offset, uint32_t len)
{
    return pwrite(fd, image + offset, len, (off_t)offset) == (ssize_t)len ? 0 : -1;
}

/* the pedal's rules: the writable areas only, and NOR's (erase to 0xFF, program clears bits) */
int flash_erase_sector(uint32_t offset)
{
    if (!flash_writable(offset, FLASH_SECTOR_SIZE) || (offset & (FLASH_SECTOR_SIZE - 1)))
        return -1;
    memset(image + offset, 0xff, FLASH_SECTOR_SIZE);
    return keep(offset, FLASH_SECTOR_SIZE);
}

int flash_program(uint32_t offset, const void *data, uint32_t len)
{
    const uint8_t *src = data;
    if (!flash_writable(offset, len))
        return -1;
    for (uint32_t i = 0; i < len; i++)
        image[offset + i] &= src[i];
    if (keep(offset, len))
        return -1;
    return memcmp(image + offset, src, len) ? -1 : 0;
}

void flash_diag(char *out, unsigned size) { snprintf(out, size, "a file"); }

void flash_status(struct flash_status *out)
{
    out->jedec = 0;
    for (int i = 0; i < 3; i++)
        out->sr[i] = out->sr_now[i] = -1;
    out->lock = FLASH_LOCK_UNSUPPORTED;
}
