/* Runs a translated effect image (a64xlate.py) on blocks of float samples: the check of the translation.
 *   a64run IMAGE KNOBS(15 floats) IN(float L,R pairs) OUT FRAMES BLOCKS [ENABLED]
 * The image is mapped as it is: byte 0 = branch to Init, byte 4 = branch to Process. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static void *slurp(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb");
    if (!f) { perror(p); exit(2); }
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *b = malloc(*n ? *n : 1);
    if (fread(b, 1, *n, f) != *n) exit(2);
    fclose(f);
    return b;
}

int main(int argc, char **argv)
{
    if (argc < 7) return 2;
    size_t isz, ksz, nin;
    void *img = slurp(argv[1], &isz);
    float *knobs = slurp(argv[2], &ksz);
    float *in = slurp(argv[3], &nin);
    int frames = atoi(argv[5]), blocks = atoi(argv[6]);
    uint8_t en = argc > 7 ? (uint8_t)atoi(argv[7]) : 1;
    uint8_t *m = mmap(0, 0x82000000u, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (m == MAP_FAILED) { perror("mmap"); return 3; }
    memcpy(m, img, isz);
    __builtin___clear_cache((char *)m, (char *)m + isz);
    void (*init)(const float *, const uint32_t *) = (void *)(m + 0);
    void (*process)(float *, uint16_t, const float *, float *, const uint8_t *, const uint32_t *, void *) = (void *)(m + 4);
    uint32_t beat = 500;
    init(knobs, &beat);
    /* optional: DUMP_SLOT (offset of the arena pointer in the image), DUMP_AT, DUMP_LEN: the arena's bytes after Init */
    const char *slot = getenv("DUMP_SLOT");
    if (slot) {
        uint8_t *arena = *(uint8_t **)(m + strtoul(slot, 0, 0));
        FILE *d = fopen("dump_init.bin", "wb");
        fwrite(arena + strtoul(getenv("DUMP_AT"), 0, 0), 1, strtoul(getenv("DUMP_LEN"), 0, 0), d);
        fclose(d);
    }
    float *out = malloc(nin);
    memcpy(out, in, nin);
    for (int b = 0; b < blocks; b++)
        process(out + (size_t)b * frames * 2, (uint16_t)frames, knobs, 0, &en, &beat, 0);
    if (slot) {
        uint8_t *arena = *(uint8_t **)(m + strtoul(slot, 0, 0));
        FILE *d = fopen("dump_end.bin", "wb");
        fwrite(arena + strtoul(getenv("DUMP_AT"), 0, 0), 1, strtoul(getenv("DUMP_LEN"), 0, 0), d);
        fclose(d);
    }
    FILE *f = fopen(argv[4], "wb");
    fwrite(out, 1, nin, f);
    fclose(f);
    return 0;
}
