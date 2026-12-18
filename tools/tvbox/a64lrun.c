/* Runs a vfx-arm64 record through the box's own loader (src/platform/linux/a64load.c): the check of a64pack.py.
 *   a64lrun RECORD KNOBS(15 floats) IN(float L,R pairs) OUT FRAMES BLOCKS */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "a64load.h"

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
    size_t rl, kl, nin;
    uint8_t *rec = slurp(argv[1], &rl);
    float *knobs = slurp(argv[2], &kl);
    float *in = slurp(argv[3], &nin);
    int frames = atoi(argv[5]), blocks = atoi(argv[6]);
    const char *why = a64_check(rec, (uint32_t)rl, 0);
    if (why) { fprintf(stderr, "a64_check: %s\n", why); return 3; }
    struct a64_module *m = a64_load(rec, (uint32_t)rl);
    if (!m) { fprintf(stderr, "a64_load failed\n"); return 4; }
    a64_init(m, knobs, 500);
    float *out = malloc(nin);
    memcpy(out, in, nin);
    for (int b = 0; b < blocks; b++)
        a64_process(m, out + (size_t)b * frames * 2, frames, knobs, 1, 500);
    FILE *f = fopen(argv[4], "wb");
    fwrite(out, 1, nin, f);
    fclose(f);
    a64_free(m);
    return 0;
}
