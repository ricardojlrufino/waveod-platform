/* See reloc.h. */
#include "engine/gp150/reloc.h"

#define MOVW_MAX    2048                /* the factory's largest module has a few hundred */
#define BRANCH_MAX  1024
#define CODE_MAX    0x20000u            /* halfword offsets in 16 bits */
#define TODO_MAX    4096
#define NONE        0xffffffffu

struct movw { uint16_t at; uint8_t rd, top; };     /* top: a movt */
struct branch { uint16_t at, to; };     /* forward only */

#ifdef WAVEOD_HOST
#define TABLES
#else
#define TABLES __attribute__((section(".sdram_bss")))
#endif
static struct movw movws[MOVW_MAX] TABLES;
static struct branch branches[BRANCH_MAX] TABLES;
enum { UNKNOWN, START, INSIDE, NEW = 4 };   /* of an instruction; NEW: while it is not known to be code */
static uint8_t map[CODE_MAX / 2] TABLES;    /* each halfword of the module */
static uint16_t todo[TODO_MAX] TABLES;      /* halfwords where code is known to start */
static uint32_t ntodo;
static uint8_t trial;                       /* NEW, or 0 */

static int moved(uint32_t v, const struct reloc_region r[RELOC_REGIONS], uint32_t *to)
{
    for (int i = 0; i < RELOC_REGIONS; i++)
        if (v - r[i].from < r[i].size) {
            *to = v - r[i].from + r[i].to;
            return 1;
        }
    return 0;
}

void reloc_words(void *dst, const void *src, uint32_t len, const struct reloc_region r[RELOC_REGIONS])
{
    const uint32_t *from = src;
    uint32_t *w = dst, to;
    for (uint32_t i = 0; i < len / 4; i++)
        if (!map[2 * i] && !map[2 * i + 1] && moved(from[i], r, &to))
            w[i] = to;
}

/* the immediate of MOVW / MOVT (encoding T3): imm4:i:imm3:imm8 */
static uint32_t imm16(const uint16_t *h)
{
    return (h[0] & 15u) << 12 | (h[0] >> 10 & 1u) << 11 | (h[1] >> 12 & 7u) << 8 | (h[1] & 255u);
}

static void set_imm16(uint16_t *h, uint32_t v)
{
    h[0] = (uint16_t)((h[0] & ~0x040fu) | (v >> 12 & 15u) | (v >> 11 & 1u) << 10);
    h[1] = (uint16_t)((h[1] & ~0x70ffu) | (v >> 8 & 7u) << 12 | (v & 255u));
}

static int32_t sext(uint32_t v, unsigned bits) { return (int32_t)(v << (32 - bits)) >> (32 - bits); }

/* the target, in halfwords, of the branch at o (B, B<cond>, CBZ / CBNZ, B.W), or NONE */
static uint32_t target(const uint16_t *h, uint32_t o, uint32_t n)
{
    uint32_t a = h[o], b;
    if ((a & 0xf000u) == 0xd000u && (a & 0x0f00u) < 0x0e00u)
        return o + 2 + (uint32_t)sext(a & 0xffu, 8);
    if ((a & 0xf800u) == 0xe000u)
        return o + 2 + (uint32_t)sext(a & 0x7ffu, 11);
    if ((a & 0xf500u) == 0xb100u)
        return o + 2 + ((a >> 9 & 1u) << 5 | (a >> 3 & 31u));
    if ((a & 0xf800u) != 0xf000u || o + 1 >= n || ((b = h[o + 1]) & 0xc000u) != 0x8000u)
        return NONE;
    uint32_t s = a >> 10 & 1u, j1 = b >> 13 & 1u, j2 = b >> 11 & 1u;
    if (b & 0x1000u) {                  /* unconditional */
        uint32_t i1 = !(j1 ^ s), i2 = !(j2 ^ s);
        return o + 2 + (uint32_t)sext(s << 23 | i1 << 22 | i2 << 21 | (a & 0x3ffu) << 11 | (b & 0x7ffu), 24);
    }
    if ((a & 0x0380u) == 0x0380u)       /* not a branch: MSR, hints, barriers */
        return NONE;
    return o + 2 + (uint32_t)sext(s << 19 | j2 << 18 | j1 << 17 | (a & 0x3fu) << 11 | (b & 0x7ffu), 20);
}

/* ---- following the code ---------------------------------------------------------------------------------- */

static int later(uint32_t at, uint32_t n)
{
    if (at >= n || map[at])
        return 0;
    if (ntodo == TODO_MAX)
        return -1;
    todo[ntodo++] = (uint16_t)at;
    return 0;
}

/* the table of a TBB / TBH at o (register PC): its entries go up to the first of their own targets */
static int table(const uint16_t *h, uint32_t o, uint32_t n, int wide)
{
    uint32_t at = o + 2, end = n;
    for (uint32_t i = 0; at + (wide ? i : i / 2) < end; i++) {
        uint32_t v = wide ? h[at + i] : h[at + i / 2] >> (i & 1u ? 8 : 0) & 0xffu;
        if (!v)                             /* the byte that fills the last halfword */
            continue;
        if (at + v < end)
            end = at + v;
        if (later(at + v, n))
            return -1;
    }
    for (uint32_t k = at; k < end; k++)
        map[k] = INSIDE | trial;
    return 0;
}

/* straight on from o until the code cannot go on; the other ways are left in `todo`. 1: that was no code: it ran into
   zeros, the end or the middle of an instruction; -1: too much for the tables */
static int follow(const uint16_t *h, uint32_t o, uint32_t n)
{
    uint32_t it = 0;                        /* instructions left of an IT block */
    while (o < n && !map[o]) {
        uint32_t a = h[o], size = a >> 11 < 0x1d ? 1 : 2, b = size == 2 && o + 1 < n ? h[o + 1] : 0, to = target(h, o, n);
        int ends;
        if (o + size > n || !a || (size == 2 && map[o + 1]))
            return 1;
        map[o] = START | trial;
        if (size == 2)
            map[o + 1] = INSIDE | trial;
        if (size == 1)
            ends = (a & 0xf800u) == 0xe000u || (a & 0xff87u) == 0x4700u || (a & 0xff00u) == 0xbd00u ||   /* b, bx, pop pc */
                   (a & 0xff87u) == 0x4687u || (a & 0xff87u) == 0x4487u || (a & 0xff00u) == 0xde00u;     /* mov / add pc, udf */
        else
            ends = (to != NONE && (b & 0x1000u)) ||                                                     /* b.w */
                   ((a & 0xffd0u) == 0xe890u && (b & 0x8000u)) || ((a & 0xffd0u) == 0xe910u && (b & 0x8000u)) ||   /* ldm pc */
                   ((a & 0xff70u) == 0xf850u && b >> 12 == 15u) || ((a & 0xfff0u) == 0xe8d0u && (b & 0xffe0u) == 0xf000u) ||
                   ((a & 0xfff0u) == 0xf7f0u && (b & 0xf000u) == 0xa000u);                               /* ldr pc, tbb, udf */
        if (size == 2 && (a & 0xf800u) == 0xf000u && (b & 0xd000u) == 0xd000u) {                         /* bl */
            uint32_t s = a >> 10 & 1u, i1 = !((b >> 13 & 1u) ^ s), i2 = !((b >> 11 & 1u) ^ s);
            to = o + 2 + (uint32_t)sext(s << 23 | i1 << 22 | i2 << 21 | (a & 0x3ffu) << 11 | (b & 0x7ffu), 24);
        }
        if (to != NONE && later(to, n))
            return -1;
        if ((a & 0xffffu) == 0xe8dfu && (b & 0xffe0u) == 0xf000u && table(h, o, n, (int)(b >> 4 & 1u)))
            return -1;
        if (ends && !it)
            return 0;
        if (it)
            it--;
        if ((a & 0xff00u) == 0xbf00u && (a & 15u))
            it = 4u - (uint32_t)__builtin_ctz(a & 15u);
        o += size;
    }
    return o >= n || (map[o] & INSIDE);
}

/* all that is reached from halfword `at`. With `sure` unset it may be data (a name has an odd address too): then
   nothing is kept when it does not look like code. -1: too much for the tables; 1: kept */
static int enter(const uint16_t *h, uint32_t at, uint32_t n, const uint32_t *w, uint32_t base, int sure)
{
    int bad = 0;
    trial = sure ? 0 : NEW;
    if (later(at, n))
        return -1;
    while (ntodo && !bad) {
        int r = follow(h, todo[--ntodo], n);
        if (r < 0)
            return -1;
        bad = r && !sure;
    }
    ntodo = 0;
    if (sure)
        return 1;
    /* an address of the module read as two short instructions: that was a table */
    for (uint32_t i = 0; i < n / 2 && !bad; i++)
        bad = map[2 * i] == (START | NEW) && map[2 * i + 1] == (START | NEW) && w[i] - base < 2 * n;
    for (uint32_t i = 0; i < n; i++)
        if (map[i] & NEW)
            map[i] = bad ? UNKNOWN : map[i] & (uint8_t)~NEW;
    return !bad;
}

int reloc_follow(const void *src, uint32_t len, uint32_t base, uint32_t init, uint32_t process)
{
    const uint16_t *h = src;
    const uint32_t *w = src;
    uint32_t n = len / 2;
    if (len > CODE_MAX)
        return -1;
    for (uint32_t i = 0; i < n; i++)
        map[i] = UNKNOWN;
    ntodo = 0;
    if (enter(h, (init - base) / 2, n, w, base, 1) < 0 || enter(h, (process - base) / 2, n, w, base, 1) < 0)
        return -1;
    for (int more = 1; more;) {
        more = 0;
        /* the functions whose address the code makes, and those in tables */
        for (uint32_t o = 0; o + 1 < n; o++) {
            uint32_t rd = h[o + 1] & 0x8f00u, low;
            if (map[o] != START || (h[o] & 0xfbf0u) != 0xf2c0u)
                continue;
            for (low = o; low-- > 0;)
                if (map[low] == START && (h[low] & 0xfbf0u) == 0xf240u && (h[low + 1] & 0x8f00u) == rd)
                    break;
            if (low == NONE)
                continue;
            uint32_t v = imm16(&h[o]) << 16 | imm16(&h[low]);
            int r = (v & 1u) && v - base < len && !map[(v - base) / 2] ? enter(h, (v - base) / 2, n, w, base, 0) : 0;
            if (r < 0)
                return -1;
            more |= r;
        }
        for (uint32_t i = len / 4; i--;) {
            uint32_t at = w[i] - base;
            int r = !map[2 * i] && !map[2 * i + 1] && (w[i] & 1u) && at < len && !map[at / 2] ?
                    enter(h, at / 2, n, w, base, 0) : 0;
            if (r < 0)
                return -1;
            more |= r;
        }
    }
    return 0;
}

/* the last movw (or, with movt_too, movw or movt) of rd before halfword `at`, or 0; the table is in order */
static const struct movw *before(uint32_t rd, uint32_t at, uint32_t nmovw, int movt_too)
{
    for (uint32_t i = nmovw; i--;)
        if (movws[i].at < at && movws[i].rd == rd && (movt_too || !movws[i].top))
            return &movws[i];
    return 0;
}

int reloc_movs(void *dst, const void *src, uint32_t len, const struct reloc_region r[RELOC_REGIONS])
{
    const uint16_t *h = src;
    uint16_t *out = dst;
    uint32_t n = len / 2, nmovw = 0, nbranch = 0;
    if (len > CODE_MAX)
        return -1;
    for (uint32_t o = 0; o < n; o += h[o] >> 11 < 0x1d || map[o] == INSIDE || (o + 1 < n && map[o + 1] == START) ? 1 : 2) {
        if (map[o] == INSIDE)               /* what was taken for an instruction before it was data */
            continue;
        uint32_t to = target(h, o, n);
        if (to != NONE && to > o && to < n) {
            if (nbranch == BRANCH_MAX)
                return -1;
            branches[nbranch++] = (struct branch){ (uint16_t)o, (uint16_t)to };
        }
        if (h[o] >> 11 < 0x1d || o + 1 >= n || (h[o + 1] & 0x8000u))
            continue;
        uint32_t kind = h[o] & 0xfbf0u, rd = h[o + 1] >> 8 & 15u;
        if (kind != 0xf240u && kind != 0xf2c0u)
            continue;
        if (nmovw == MOVW_MAX)
            return -1;
        movws[nmovw++] = (struct movw){ (uint16_t)o, (uint8_t)rd, kind == 0xf2c0u };
        if (kind == 0xf240u)
            continue;
        const struct movw *m = before(rd, o, nmovw, 0);
        uint32_t high = imm16(&h[o]) << 16, fall = m ? m->at : NONE, new_high = 0;
        int found = 0;
        for (uint32_t i = 0; i <= nbranch; i++) {       /* the fall-through, then each branch to this movt */
            uint32_t at = fall, to32;
            if (i < nbranch) {
                if (branches[i].to > o || (fall != NONE && branches[i].to <= fall))
                    continue;
                m = before(rd, branches[i].at, nmovw, 1);       /* a movw still waiting for its movt */
                at = m && !m->top ? m->at : NONE;
            }
            if (at == NONE || !moved(high | imm16(&h[at]), r, &to32))
                continue;
            if (found && new_high != to32 >> 16)
                return -1;
            found = 1;
            new_high = to32 >> 16;
            set_imm16(&out[at], to32 & 0xffffu);
        }
        if (found)
            set_imm16(&out[o], new_high);
    }
    return 0;
}
