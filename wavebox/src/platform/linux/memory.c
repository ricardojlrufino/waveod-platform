/* See linux.h. The same map as tools/wavebox/fxprobe, which proves the modules bit by bit in it. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include "linux.h"

static const struct { uint32_t at, size; } regions[] = {
    { 0x00020000u, 0x00060000u },       /* effect code */
    { 0x20200000u, 0x00060000u },       /* OCRAM windows */
    { 0x60800000u, 0x00280000u },       /* library, cabinets */
    { 0x80500000u, 0x01a00000u },       /* SDRAM windows */
    { 0xe000e000u, 0x00001000u },       /* SCS: FPDSCR, SysTick */
};

static void load_file(const char *dir, const char *name, uint32_t at)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        perror(path);
        exit(1);
    }
    for (ssize_t n; (n = read(fd, (void *)(uintptr_t)at, 0x10000)) > 0;)
        at += (uint32_t)n;
    close(fd);
}

void memory_init(const char *dir)
{
    for (unsigned i = 0; i < sizeof regions / sizeof regions[0]; i++) {
        void *want = (void *)(uintptr_t)regions[i].at;
        if (mmap(want, regions[i].size, PROT_READ | PROT_WRITE | PROT_EXEC,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) != want) {
            fprintf(stderr, "region 0x%08x: ", (unsigned)regions[i].at);
            perror("mmap");
            exit(1);
        }
    }
    load_file(dir, "library.bin", 0x60800000u);
    load_file(dir, "cabs.bin", 0x609c0000u);
}
