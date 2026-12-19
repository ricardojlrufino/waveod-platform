/*
 * platform/flash.h over a file that holds what the pedal's flash keeps of its own: the preset store and the VFX
 * slots. Erase and program behave as NOR (bits only go to 0), which the log store counts on.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "engine/gp150/vfx.h"
#include "linux.h"
#include "platform/flash.h"
#include "platform/time.h"
#include "ui/gp150/gp_presets.h"

#define AREA (VFX_END - GP_STORE_AT)

static uint8_t *area;
static uint32_t written_at;

uint32_t flash_written_at(void) { return written_at; }

void flash_open(const char *path)
{
    int fd = open(path, O_RDWR | O_CREAT, 0600);
    struct stat s;
    if (fd < 0 || fstat(fd, &s)) {
        perror(path);
        exit(1);
    }
    if (s.st_size < (off_t)AREA) {              /* a new one, or cut short: erased from there on */
        static uint8_t blank[FLASH_SECTOR_SIZE];
        memset(blank, 0xff, sizeof blank);
        lseek(fd, s.st_size, SEEK_SET);
        for (off_t left = AREA - s.st_size; left > 0; left -= FLASH_SECTOR_SIZE)
            if (write(fd, blank, left < (off_t)FLASH_SECTOR_SIZE ? (size_t)left : FLASH_SECTOR_SIZE) <= 0) {
                perror(path);
                exit(1);
            }
    }
    area = mmap(0, AREA, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (area == MAP_FAILED) {
        perror(path);
        exit(1);
    }
}

const uint8_t *flash_ptr(uint32_t offset, uint32_t len)
{
    if (!area || offset < GP_STORE_AT || offset - GP_STORE_AT > AREA || len > AREA - (offset - GP_STORE_AT))
        return 0;
    return area + (offset - GP_STORE_AT);
}

/* to the eMMC before the caller counts on it */
static int keep(uint32_t offset, uint32_t len)
{
    written_at = time_ms();
    uint32_t page = (uint32_t)sysconf(_SC_PAGESIZE), from = (offset - GP_STORE_AT) & ~(page - 1u);
    return msync(area + from, offset - GP_STORE_AT + len - from, MS_SYNC) ? -1 : 0;
}

int flash_erase_sector(uint32_t offset)
{
    if ((offset & (FLASH_SECTOR_SIZE - 1)) || !flash_ptr(offset, FLASH_SECTOR_SIZE))
        return -1;
    memset(area + (offset - GP_STORE_AT), 0xff, FLASH_SECTOR_SIZE);
    return keep(offset, FLASH_SECTOR_SIZE);
}

int flash_program(uint32_t offset, const void *data, uint32_t len)
{
    if (!flash_ptr(offset, len))
        return -1;
    const uint8_t *src = data;
    uint8_t *to = area + (offset - GP_STORE_AT);
    for (uint32_t i = 0; i < len; i++)
        to[i] &= src[i];
    return !keep(offset, len) && !memcmp(to, src, len) ? 0 : -1;
}
