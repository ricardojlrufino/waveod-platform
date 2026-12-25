/*
 * The pedal.h of the panel for the wavebox over the cable (env:cabo): waveOD's group 0xF (src/editor, src/board/gp150/box_msgs.h)
 * instead of the Valeton Suite of pedal.c. The SysEx packets of editor/link.c travel as a byte stream in the COBS frames of the
 * serial line, each frame marked by 0xF1 (src/platform/linux/link.c). One request at a time; what the box says
 * (rig, block, catalog) fills `struct pedal` as pedal.c does, so the screens do not know the difference.
 */
#ifdef PEDAL_UART
#include "pedal.h"
#include <string.h>
#include "editor/lzo.h"         /* waveOD's */
#ifdef ARDUINO
#include <esp_heap_caps.h>
#define BIG(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
#else
#include <stdlib.h>
#define BIG(n) malloc(n)
#endif

#define CMD_INFO     0x1F000001u
#define CMD_LIST     0x1F000002u
#define CMD_LOAD     0x1F000005u
#define CMD_RIG      0x1F000015u
#define CMD_BLOCK    0x1F000016u
#define CMD_CATALOG  0x1F000017u
#define CMD_EDIT     0x1F000018u
#define CMD_VFX_INFO   0x1F000030u
#define CMD_VFX_WRITE  0x1F000032u
#define CMD_VFX_RELOAD 0x1F000033u

enum { OP_PARAM, OP_ON, OP_PLACE, OP_MOVE, OP_REMOVE, OP_REPLACE, OP_ROUTE, OP_JOINT, OP_SAVE = 11, OP_NAME = 17 };

#define FRAME_EDITOR 0xF1               /* link.c's */
#define CHUNK        90                 /* bytes of a transfer in a SysEx packet: 14 + 2 * 90 fits a frame of 199 */
#define SYSEX_MAX    512
#define RX_MAX       16384
#define BODY_MAX     0x2400
#define DATA_MAX     40
#define QUEUE        32
#define ANSWER_MS    4000
#define TRIES        4
#define POLL_MS      250                /* the rig asked again when nothing else is going on */
#define SETTLE_MS    120
#define MUTE_MS      8000
#define RELOAD_MS    4000               /* the box lists the effects again after answering */
#define PACKET_GAP   2                  /* ms between two packets of a request */

#define ROOM        7980                /* a slot of the box */
#define PART_HEAD   80
#define PART_ROOM   (ROOM - PART_HEAD)
#define PARTS       8
#define SLOTS       150
#define INFO_LEN    (24 + 40 * SLOTS)
#define MENUS       CAT_MENUS
#define MORE_ITEMS  SLOTS
#define NAMES_MAX   240
#define ERR_RIG     (-10)

struct pedal pedal = { .error = "" };

struct request {
    uint32_t cmd;
    uint8_t len, wait;                  /* wait: a write (stales a rig read before it) */
    uint8_t data[DATA_MAX];
    const uint8_t *ext;                 /* a long payload kept by someone else (a VFX part), `ext_len` bytes after `data` */
    int ext_len;
};

static struct request queue[QUEUE];
static int queued, tries;
static uint32_t now, sent_at, poll_at, heard_at;
static int stale;                       /* an edit was queued after the rig was asked */
static int sending;                     /* a request is out and waits for its answer */

/* the transfer going out: SysEx packets, a few per poll */
static uint8_t *tx;                     /* PSRAM: the DRAM of the ESP32 has no room for these */
static int tx_len, tx_at;
static uint32_t tx_at_ms;

/* the one coming in */
static uint8_t sysex[SYSEX_MAX];
static int sysex_len, in_sysex;
static uint8_t *rx;
static int rx_total, rx_got;
static uint8_t *body, *plain;

/* what is to be asked (reads) */
static int want_rig, want_list, asked_rig, asked_list, blocks_todo, block_asked;
static uint32_t gen_known, loads_known;
static int gen_valid;
static int turned_on;                   /* the last block turned on here (block + 1), and when */
static uint32_t turned_at;

/* the effects of the box: the catalog by menu, read page by page */
static struct {
    char *room;
    int size, used;
    const struct cat_effect *(*list)[SLOTS];
    int count[CAT_MENUS];
    int menu, first;                    /* the page asked next; menu MENUS = all read, -1 = to start */
    int asking;
} mine;
static unsigned lists_read;

static struct {                         /* the install of an effect */
    const uint8_t *file;
    int len, parts, part, asked;
    uint8_t slot[PARTS];
    uint8_t *message;                   /* one part, ROOM + 4 */
    uint32_t asked_at;
} job;

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t get32(const uint8_t *p) { return get16(p) | (uint32_t)get16(p + 2) << 16; }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }
static float get_float(const uint8_t *p) { uint32_t v = get32(p); float f; memcpy(&f, &v, 4); return f; }

/* reads {u8 n, n bytes} at *p into out (room bytes, ended); false = it does not fit the data */
static int get_text(const uint8_t **p, const uint8_t *end, char *out, int room)
{
    if (*p >= end)
        return 0;
    int n = **p;
    if (end - *p < 1 + n)
        return 0;
    if (out) {
        int k = n < room - 1 ? n : room - 1;
        memcpy(out, *p + 1, (size_t)k);
        out[k] = 0;
    }
    *p += 1 + n;
    return 1;
}

/* ---- the transport --------------------------------------------------------------------------------------- */

/* a request as a transfer: {cmd, n, the payload in an LZO stream} */
static void make(uint32_t cmd, const uint8_t *a, int an, const uint8_t *b, int bn)
{
    int n = an + bn;
    if (an)
        memcpy(plain, a, (size_t)an);
    if (bn)
        memcpy(plain + an, b, (size_t)bn);
    put32(tx, cmd);
    uint32_t z = n ? lzo1x_store(plain, (uint32_t)n, tx + 8) : 0;
    put32(tx + 4, z);
    tx_len = (int)z + 8;
    tx_at = 0;
}

/* the packets of the transfer in `tx` the line takes now; 1 = all went */
static int send_some(pedal_send send)
{
    int done = 0;
    while (tx_at < tx_len && done < 2 && (done || now - tx_at_ms >= PACKET_GAP)) {
        uint8_t f[1 + 13 + 2 * CHUNK + 1];
        int n = tx_len - tx_at < CHUNK ? tx_len - tx_at : CHUNK, sum = 0;
        static const uint8_t head[7] = { 0xF0, 0x21, 0x25, 0x4D, 0x50, 0x00, 0x00 };
        f[0] = FRAME_EDITOR;
        memcpy(f + 1, head, sizeof head);
        for (int i = 0; i < n; i++) {
            f[14 + 2 * i] = tx[tx_at + i] >> 4;
            f[15 + 2 * i] = tx[tx_at + i] & 15;
            sum += (tx[tx_at + i] >> 4) + (tx[tx_at + i] & 15);
        }
        f[8] = (uint8_t)(sum & 0x7f);
        f[9] = 0x11;                    /* a request */
        f[10] = (uint8_t)(tx_len & 0x7f);
        f[11] = (uint8_t)(tx_len >> 7);
        f[12] = (uint8_t)(tx_at & 0x7f);
        f[13] = (uint8_t)(tx_at >> 7);
        f[14 + 2 * n] = 0xF7;
        if (!send(f, 14 + 2 * n + 1))
            break;
        tx_at += n;
        tx_at_ms = now;
        done++;
    }
    return tx_at >= tx_len;
}

static void on_message(uint32_t cmd, const uint8_t *p, int n);

static void on_transfer(const uint8_t *data, int len)
{
    for (int at = 0; at + 8 <= len;) {
        uint32_t cmd = get32(data + at), n = get32(data + at + 4);
        if (n > (uint32_t)(len - at - 8))
            break;
        uint32_t size = BODY_MAX;
        if (n == 0 || lzo1x_decompress(data + at + 8, n, body, &size))
            size = 0;
        on_message(cmd, body, (int)size);
        at += (int)n + 8;
    }
}

static void on_sysex(const uint8_t *p, int len)
{
    int nbytes = (len - 14) / 2;
    if (len < 14 || p[3] != 0x4D || p[4] != 0x50 || nbytes < 1)
        return;
    int total = p[9] | p[10] << 7, off = p[11] | p[12] << 7;
    if (off == 0) {
        rx_total = total;
        rx_got = 0;
    }
    if (off != rx_got || rx_got + nbytes > rx_total || rx_total > RX_MAX)
        return;
    for (int i = 0; i < nbytes; i++)
        rx[rx_got + i] = (uint8_t)(p[13 + 2 * i] << 4 | (p[14 + 2 * i] & 0x0f));
    rx_got += nbytes;
    if (rx_got == rx_total) {
        const int whole = rx_total;
        rx_total = rx_got = 0;
        on_transfer(rx, whole);
    }
}

/* ---- state helpers --------------------------------------------------------------------------------------- */

static void read_rig_in(uint32_t ms) { want_rig = 1; poll_at = now + ms; }

static void push(uint32_t cmd, const uint8_t *data, int len, int write)
{
    if (!pedal.linked)
        return;
    if (queued == QUEUE) {              /* does not happen touching the screen; if it does, what the box has is true */
        read_rig_in(0);
        return;
    }
    struct request *r = &queue[queued++];
    r->cmd = cmd;
    r->len = (uint8_t)len;
    r->wait = (uint8_t)write;
    r->ext = 0;
    r->ext_len = 0;
    if (len)
        memcpy(r->data, data, (size_t)len);
    if (write)
        stale = 1;
}

static void pop(void)
{
    memmove(queue, queue + 1, sizeof queue[0] * (size_t)--queued);
    tries = 0;
    sending = 0;
}

static int writes_waiting(void)
{
    for (int i = 0; i < queued; i++)
        if (queue[i].wait)
            return 1;
    return 0;
}

static void edit(uint32_t op, int a, int b, int c, float v, const char *text)
{
    uint8_t d[DATA_MAX] = { 0 };
    int n = 20;
    uint32_t bits;
    put32(d, op);
    put32(d + 4, (uint32_t)a);
    put32(d + 8, (uint32_t)b);
    put32(d + 12, (uint32_t)c);
    memcpy(&bits, &v, 4);
    put32(d + 16, bits);
    if (text) {
        int k = 0;
        while (k < 16 && text[k])
            d[21 + k] = (uint8_t)text[k], k++;
        d[20] = (uint8_t)k;
        n = 21 + k;
    }
    push(CMD_EDIT, d, n, 1);
}

static void touched(void)
{
    pedal.changed = 1;
    pedal.revision++;
}

/* ---- the effects of the box ------------------------------------------------------------------------------ */

static void *mine_take(int n)
{
    n = (n + 7) & ~7;
    if (n > mine.size - mine.used)
        return 0;
    mine.used += n;
    return mine.room + mine.used - n;
}

void pedal_memory(void *room, int size)
{
    if (!tx) {
        tx = BIG(ROOM + 64);
        plain = BIG(ROOM + 64);
        rx = BIG(RX_MAX);
        body = BIG(BODY_MAX);
    }
    if (!tx || !plain || !rx || !body)
        return;
    const int lists = (int)sizeof *mine.list * MENUS;
    if (!room || size < ROOM + 4 + lists + 4096)
        return;
    mine.room = room;
    mine.size = size;
    mine.used = 0;
    job.message = mine_take(ROOM + 8);
    mine.list = mine_take(lists);
    mine.room += mine.used;             /* the rest is the effects' */
    mine.size -= mine.used;
    mine.used = 0;
}

static void mine_start(void)
{
    mine.menu = mine.first = mine.asking = 0;
    mine.used = 0;
    memset(mine.count, 0, sizeof mine.count);
    pedal.effects++;
}

static char *mine_text(const uint8_t **p, const uint8_t *end)
{
    if (*p >= end || end - *p < 1 + **p)
        return 0;
    int n = **p;
    char *to = mine_take(n + 1);
    if (!to)
        return 0;
    memcpy(to, *p + 1, (size_t)n);
    to[n] = 0;
    *p += 1 + n;
    return to;
}

/* one page of the catalog: items, then (box_msgs.c) their cost and parameters */
static void take_catalog_page(const uint8_t *p, int n);

static void take_catalog(const uint8_t *p, int n)
{
    const int menu = mine.menu;
    if (!mine.asking || n < 13 || (int)get32(p) != menu)
        return;
    const int used = mine.used, count = mine.count[menu];
    take_catalog_page(p, n);
    if (mine.asking) {                  /* not taken (no memory, or damaged): that menu stays as it was, the reading goes on */
        mine.asking = 0;
        mine.used = used;
        mine.count[menu] = count;
        mine.menu++;
        mine.first = 0;
        if (mine.menu == MENUS) {
            lists_read++;
            pedal.effects++;
        }
    }
}

static void take_catalog_page(const uint8_t *p, int n)
{
    const uint8_t *end = p + n;
    int count = (int)get32(p + 4), first = (int)get32(p + 8), items = p[12];
    if (first != mine.first)
        return;
    p += 13;
    mine.asking = 2;                    /* until it is all taken */
    struct cat_effect *e[255];
    for (int i = 0; i < items; i++) {
        if (end - p < 7)
            return;
        e[i] = mine_take(sizeof **e);
        if (!e[i])
            return;
        e[i]->id = get32(p + 2);
        e[i]->nparams = 0;
        e[i]->cost = 0;
        e[i]->params = 0;
        p += 7;
        if (!(e[i]->name = mine_text(&p, end)) || !(e[i]->type = mine_text(&p, end)))
            return;
    }
    if (items && p < end && *p++ == 1) {
        for (int i = 0; i < items; i++) {
            if (end - p < 2)
                return;
            e[i]->cost = p[0];
            int np = p[1];
            p += 2;
            struct cat_param *k = mine_take((int)sizeof *k * (np + 1));
            if (!k || np > CAT_KNOBS)
                return;
            e[i]->params = k;
            e[i]->nparams = (uint8_t)np;
            for (int j = 0; j < np; j++) {
                if (end - p < 18)
                    return;
                k[j].knob = p[0];
                k[j].sync = p[1];
                k[j].min = get_float(p + 2);
                k[j].max = get_float(p + 6);
                k[j].step = get_float(p + 10);
                k[j].def = get_float(p + 14);
                p += 18;
                if (!(k[j].name = mine_text(&p, end)) || !(k[j].step > 0) || !(k[j].max >= k[j].min))
                    return;
            }
            for (int j = 0; j < np; j++)           /* the switch each synced value follows is marked as such */
                for (int s = 0; k[j].sync >> 4 == 1 && s < np; s++)
                    if (k[s].knob == (k[j].sync & 15) && !k[s].sync)
                        k[s].sync = (uint8_t)(0x20 | k[j].knob);
        }
    }
    for (int i = 0; i < items && mine.count[mine.menu] < SLOTS; i++)
        mine.list[mine.menu][mine.count[mine.menu]++] = e[i];
    mine.asking = 0;
    mine.first += items;
    if (!items || mine.first >= count || mine.count[mine.menu] >= SLOTS) {
        mine.menu++;
        mine.first = 0;
        if (mine.menu == MENUS) {
            lists_read++;
            pedal.effects++;
        }
    }
}

int pedal_own(void) { return 1; }
unsigned pedal_lists_read(void) { return lists_read; }
int pedal_effects(int menu) { return menu >= 0 && menu < MENUS ? mine.count[menu] : 0; }

const struct cat_effect *pedal_effect_at(int menu, int i)
{
    return i < 0 || i >= pedal_effects(menu) ? 0 : mine.list[menu][i];
}

int pedal_installed(int menu, uint32_t id)
{
    for (int i = 0; i < pedal_effects(menu); i++)
        if (mine.list[menu][i]->id == id)
            return 1;
    return 0;
}

static int index_of(int menu, const struct cat_effect *e)
{
    for (int i = 0; i < pedal_effects(menu); i++)
        if (mine.list[menu][i] == e || mine.list[menu][i]->id == e->id)
            return i;
    return -1;
}

/* ---- what the box answers -------------------------------------------------------------------------------- */

static void defaults(int b)
{
    const struct cat_effect *e = pedal_effect(b);
    memset(pedal.knob[b], 0, sizeof pedal.knob[b]);
    for (int k = 0; e && k < e->nparams; k++)
        pedal.knob[b][e->params[k].knob] = e->params[k].def;
}

static void take_rig(const uint8_t *p, int n)
{
    const uint8_t *end = p + n;
    struct pedal_route r;
    uint8_t on[MENUS], present[MENUS];
    uint32_t id[MENUS];
    char name[PEDAL_NAME];
    int count;
    if (n < 25 || writes_waiting() || stale) {          /* from before what changed here */
        asked_rig = 0;
        if (stale && !writes_waiting())
            stale = 0;
        read_rig_in(SETTLE_MS);
        return;
    }
    asked_rig = 0;
    uint32_t gen = get32(p), loads = get32(p + 4);
    int index = get16(p + 8), dirty = p[10];
    memset(&r, 0xff, sizeof r);
    r.mode = p[14], r.split = p[15], r.merge = p[16], r.zero = 0;
    memcpy(r.joint, p + 17, 6);
    r.zero2[0] = r.zero2[1] = 0;
    p += 25;                                            /* ..., scene active, scenes in play */
    if (!get_text(&p, end, name, sizeof name))
        return;
    for (int i = 0; i < 4; i++)
        if (!get_text(&p, end, 0, 0))
            return;
    if (p >= end)
        return;
    count = *p++;
    uint8_t order[MENUS], path = 0;
    for (int i = 0; i < count && p < end; i++, p++)
        if (i < MENUS && *p < MENUS)
            order[path++] = *p;
    if (p >= end)
        return;
    int slots = *p++;
    memset(on, 0, sizeof on);
    memset(present, 0, sizeof present);
    for (int b = 0; b < MENUS; b++)
        id[b] = PEDAL_NONE;
    for (int i = 0; i < slots; i++) {
        if (end - p < 12)
            return;
        int slot = p[0];
        if (slot < MENUS) {
            on[slot] = p[1] != 0;
            r.menu[slot] = p[2];
            id[slot] = get32(p + 5);
            r.cell[slot] = p[9];
            present[slot] = 1;
        }
        p += 12;
        if (!get_text(&p, end, 0, 0) || !get_text(&p, end, 0, 0))
            return;
    }
    /* told: take it */
    pedal.preset = index;
    pedal.changed = dirty;
    memcpy(pedal.name, name, PEDAL_NAME);
    pedal.name[PEDAL_NAME - 1] = 0;
    pedal.routed = 1;
    if (turned_on && !on[turned_on - 1] && pedal.on[turned_on - 1] && now - turned_at < 2000)
        pedal.refused = turned_on;
    unsigned seen = 0;
    for (int i = 0; i < path; i++)
        seen |= 1u << order[i];
    for (int b = 0; b < MENUS; b++)
        if (!(seen >> b & 1))
            order[path++] = (uint8_t)b;
    memcpy(pedal.order, order, MENUS);
    memcpy(pedal.on, on, MENUS);
    memcpy(pedal.present, present, MENUS);
    pedal.route = r;
    int changed_ids = 0;
    for (int b = 0; b < MENUS; b++) {
        changed_ids |= id[b] != pedal.id[b];
        pedal.id[b] = id[b];
    }
    pedal.revision++;
    if (!gen_valid || gen != gen_known || loads != loads_known || changed_ids || !pedal.ready) {
        gen_known = gen;
        loads_known = loads;
        gen_valid = 1;
        blocks_todo = 0;
        for (int b = 0; b < MENUS; b++)
            if (present[b])
                blocks_todo |= 1 << b;
    }
    if (!blocks_todo)
        pedal.ready = 1;
}

static void take_block(const uint8_t *p, int n)
{
    const uint8_t *end = p + n;
    if (n < 9 || block_asked < 0 || (int)get32(p) != block_asked)
        return;
    int b = block_asked;
    block_asked = -1;
    if (writes_waiting() || stale) {    /* from before what was changed here: everything again */
        blocks_todo = 0;
        gen_valid = 0;
        read_rig_in(SETTLE_MS);
        return;
    }
    blocks_todo &= ~(1 << b);
    if (get32(p + 4)) {
        if (!blocks_todo)
            pedal.ready = 1;
        return;
    }
    int np = p[8];
    p += 9;
    {
        memset(pedal.knob[b], 0, sizeof pedal.knob[b]);
        for (int k = 0; k < np; k++) {
            if (end - p < 22)
                break;
            int knob = p[0];
            float value = get_float(p + 18);
            p += 22;
            if (knob < CAT_KNOBS)
                pedal.knob[b][knob] = value;
            if (!get_text(&p, end, 0, 0) || !get_text(&p, end, 0, 0) || p >= end)
                break;
            for (int o = *p++; o > 0; o--)
                if (!get_text(&p, end, 0, 0))
                    break;
        }
    }
    pedal.revision++;
    if (!blocks_todo)
        pedal.ready = 1;
}

static void take_list(const uint8_t *p, int n)
{
    asked_list = 0;
    if (n < 4)
        return;
    int count = get16(p);
    for (int i = 0; i < PEDAL_PRESETS && i < count && 4 + 19 * (i + 1) <= n; i++) {
        memcpy(pedal.names[i], p + 4 + 19 * i + 2, 12);
        pedal.names[i][12] = 0;
    }
    pedal.revision++;
}

/* ---- installing an effect -------------------------------------------------------------------------------- */

static uint32_t crc32(uint32_t c, const uint8_t *p, int n)
{
    for (c = ~c; n--; ) {
        c ^= *p++;
        for (int i = 0; i < 8; i++)
            c = c & 1 ? c >> 1 ^ 0xedb88320u : c >> 1;
    }
    return ~c;
}

static void job_end(const char *error)
{
    pedal.job = JOB_NONE;
    pedal.error = error;
    pedal.revision++;
}

static int part_of(int k, uint8_t *out)
{
    if (job.parts == 1) {
        memcpy(out, job.file, (size_t)job.len);
        return job.len;
    }
    int at = k * PART_ROOM, n = job.len - at < PART_ROOM ? job.len - at : PART_ROOM;
    memset(out, 0, PART_HEAD);
    memcpy(out, "VFXP", 4);
    out[4] = 1;
    out[6] = PART_HEAD;
    put32(out + 8, (uint32_t)(PART_HEAD + n));
    memcpy(out + 16, job.file + 16, 48);
    out[64] = (uint8_t)k;
    out[65] = (uint8_t)job.parts;
    put32(out + 68, (uint32_t)job.len);
    memcpy(out + 72, job.file + 12, 4);
    memcpy(out + PART_HEAD, job.file + at, (size_t)n);
    put32(out + 12, crc32(0, out, PART_HEAD + n));
    return PART_HEAD + n;
}

void pedal_install(const uint8_t *file, int len)
{
    if (pedal.job || !job.message)
        return;
    if (!pedal.ready) {
        job_end("Conecte a pedaleira primeiro");
        return;
    }
    if (len < 128 || len > PEDAL_FILE || memcmp(file, "VFX", 4) || get32(file + 8) != (uint32_t)len || file[34] >= 12) {
        job_end("O arquivo não é um efeito da GP-150");
        return;
    }
    job.file = file;
    job.len = len;
    job.parts = len <= ROOM ? 1 : (len + PART_ROOM - 1) / PART_ROOM;
    job.part = job.asked = 0;
    pedal.percent = 0;
    pedal.error = "";
    pedal.job = JOB_SLOTS;
    pedal.revision++;
}

void pedal_restart(void)
{
    if (pedal.job || !pedal.linked)
        return;
    pedal.job = JOB_RESTART;
    pedal.error = "";
    pedal.revision++;
    job.asked_at = now;
    job.part = 0;
    push(CMD_VFX_RELOAD, 0, 0, 1);
}

static void take_info(const uint8_t *p, int n)
{
    int slots = n < 24 ? 0 : (n - 24) / 40, found = 0;
    if (pedal.job != JOB_SLOTS || !slots)
        return;
    const int exact = !memcmp(p + 4, job.file + 16, 16);
    const int converts = !memcmp(p + 4, "vfx-arm64", 10) && !memcmp(job.file + 16, "gp150", 6);
    if (!(exact || converts) || slots > SLOTS) {
        job_end("A pedaleira não aceita este efeito");
        return;
    }
    if (job.parts > PARTS || job.parts > get16(p + 22)) {
        job_end("O efeito é grande demais");
        return;
    }
    for (int empty = 0; empty < 2; empty++)
        for (int i = 0; i < slots && found < job.parts; i++) {
            const uint8_t *s = p + 24 + 40 * i;
            int same = get32(s + 8) == get32(job.file + 36) && s[12] == job.file[34] && get16(s + 2) != 1;
            if (empty ? get16(s + 2) == 1 : same)
                job.slot[found++] = (uint8_t)get16(s);
        }
    if (found < job.parts)
        job_end("Não há posição livre na pedaleira");
    else
        pedal.job = JOB_WRITE;
}

static void take_written(const uint8_t *p, int n)
{
    static const char *const why[] = { 0, "A pedaleira não tem essa posição", "O efeito é grande demais",
        "O arquivo não é um efeito da GP-150", "O arquivo chegou com defeito", "O efeito é de outra pedaleira",
        "O bloco do efeito não existe", "A pedaleira não conseguiu gravar", "O conteúdo do efeito é inválido" };
    if (pedal.job != JOB_WRITE || n < 8 || get32(p) != job.slot[job.part])
        return;
    uint32_t status = get32(p + 4);
    if (status) {
        job_end(status < sizeof why / sizeof *why ? why[status] : "A pedaleira recusou o efeito");
        return;
    }
    if (++job.part < job.parts)
        return;
    pedal.percent = 100;
    pedal.restart_due = 1;
    job_end("");
}

static void job_poll(void)
{
    if (pedal.job == JOB_SLOTS && !queued && !sending && (!job.asked || now - job.asked_at > ANSWER_MS / 2)) {
        if (job.asked++ == 6) {
            job_end("Atualize o waveOD da pedaleira");
            return;
        }
        job.asked_at = now;
        push(CMD_VFX_INFO, 0, 0, 0);
    }
    if (pedal.job == JOB_WRITE && !queued && !sending) {
        uint8_t *m = job.message;
        put32(m, job.slot[job.part]);
        int n = part_of(job.part, m + 4);
        struct request *r = &queue[queued++];
        r->cmd = CMD_VFX_WRITE;
        r->len = 0;
        r->wait = 1;
        r->ext = m;
        r->ext_len = n + 4;
        pedal.percent = job.part * 100 / job.parts;
        stale = 1;
    }
    if (pedal.job == JOB_RESTART && job.part == -1 && now - job.asked_at > RELOAD_MS && !queued && !sending) {
        job.part = 0;
        job_end("");
        mine.menu = -1;
    } else if (pedal.job == JOB_RESTART && job.part != -1 && now - job.asked_at > 2 * ANSWER_MS && !queued && !sending) {
        job_end("A pedaleira não reiniciou");
    }
}

/* ---- dispatch -------------------------------------------------------------------------------------------- */

static void on_message(uint32_t cmd, const uint8_t *p, int n)
{
    heard_at = now;
    pedal.revision++;
    if (sending && queued && queue[0].cmd == cmd)
        pop();
    switch (cmd) {
    case CMD_RIG: take_rig(p, n); break;
    case CMD_BLOCK: take_block(p, n); break;
    case CMD_LIST: take_list(p, n); break;
    case CMD_CATALOG: take_catalog(p, n); break;
    case CMD_VFX_INFO: take_info(p, n); break;
    case CMD_VFX_WRITE: take_written(p, n); break;
    case CMD_VFX_RELOAD:
        if (pedal.job == JOB_RESTART) {         /* the box lists the effects again in place: its lists are read when it has done */
            pedal.restart_due = 0;
            job.asked_at = now;
            job.part = -1;
        }
        break;
    case CMD_EDIT:
        if (n >= 12) {
            uint32_t op = get32(p);
            int res = (int)get32(p + 4);
            if (op == OP_SAVE && res == 0) {
                pedal.saved = 1;
                pedal.changed = 0;
                want_list = 1;
            }
            if (!writes_waiting() && res >= 0) {
                gen_known = get32(p + 8);       /* what was edited here is known here */
            }
            if (res < 0 && op != OP_NAME)
                read_rig_in(0);                 /* refused: what the box has is true */
            else if (op != OP_PARAM && op != OP_ON && op != OP_NAME)
                read_rig_in(SETTLE_MS);
        }
        break;
    case CMD_LOAD:
        read_rig_in(0);
        break;
    default: break;
    }
}

void pedal_packet(const uint8_t *p, int len)
{
    if (len < 2 || p[0] != FRAME_EDITOR)
        return;
    for (int i = 1; i < len; i++) {
        uint8_t b = p[i];
        if (b == 0xF0) {
            in_sysex = 1;
            sysex_len = 0;
        } else if (b & 0x80 && b != 0xF7) {
            in_sysex = 0;
            continue;
        }
        if (!in_sysex)
            continue;
        if (sysex_len < SYSEX_MAX)
            sysex[sysex_len++] = b;
        if (b == 0xF7) {
            in_sysex = 0;
            if (sysex_len < SYSEX_MAX)
                on_sysex(sysex, sysex_len);
        }
    }
}

void pedal_linked(int yes, uint32_t now_ms)
{
    if (pedal.linked == yes)
        return;
    now = now_ms;
    pedal.linked = yes;
    pedal.ready = 0;
    pedal.revision++;
    queued = tries = sending = tx_len = tx_at = 0;
    asked_rig = asked_list = stale = 0;
    in_sysex = rx_total = rx_got = 0;
    gen_valid = 0;
    blocks_todo = 0;
    block_asked = -1;
    if (pedal.job == JOB_RESTART && !yes) {
        pedal.restart_due = 0;
        job_end("");
    } else if (pedal.job) {
        job_end("A conexão com a pedaleira caiu");
    }
    heard_at = now;
    want_list = 1;
    pedal.routed = 1;                   /* the box always speaks of blocks */
    mine.menu = -1;
    read_rig_in(0);
}

/* what to ask when nothing waits */
static void next_read(void)
{
    if (queued || sending || tx_len > tx_at)
        return;
    if (blocks_todo) {
        for (int b = 0; b < MENUS; b++)
            if (blocks_todo >> b & 1) {
                uint8_t d[4];
                put32(d, (uint32_t)b);
                block_asked = b;
                push(CMD_BLOCK, d, 4, 0);
                return;
            }
    }
    if (want_rig && (int32_t)(now - poll_at) >= 0) {
        want_rig = 0;
        asked_rig = 1;
        stale = 0;
        push(CMD_RIG, 0, 0, 0);
    } else if (pedal.ready && want_list) {
        uint8_t d[1] = { 0 };
        want_list = 0;
        asked_list = 1;
        push(CMD_LIST, d, 0, 0);
    } else if (pedal.ready && mine.room && !pedal.job) {
        if (mine.menu < 0)
            mine_start();
        if (mine.menu < MENUS) {
            uint8_t d[8];
            put32(d, (uint32_t)mine.menu);
            put32(d + 4, (uint32_t)mine.first);
            mine.asking = 1;
            push(CMD_CATALOG, d, 8, 0);
        }
    }
    if (!want_rig && !queued && !asked_rig && now - poll_at >= POLL_MS) {
        want_rig = 1;
        poll_at = now;
    }
}

void pedal_poll(uint32_t now_ms, pedal_send send)
{
    now = now_ms;
    if (!pedal.linked)
        return;
    if (tx_at < tx_len)                                 /* a request is being sent */
        if (send_some(send) && sending)
            sent_at = now;
    if (pedal.ready)
        heard_at = now;
    else if (now - heard_at > MUTE_MS) {                /* on, and no answer for so long: the line is of no use */
        heard_at = now;
        pedal.redial = 1;
    }
    job_poll();
    next_read();
    if (!queued || tx_at < tx_len)
        return;
    if (sending && now - sent_at < ANSWER_MS)
        return;
    if (sending) {                                      /* no answer */
        if (++tries == TRIES) {
            if (queue[0].wait) {
                pedal.lost = 1;
                read_rig_in(0);
            }
            if (queue[0].cmd == CMD_RIG)
                asked_rig = 0;
            if (queue[0].cmd == CMD_CATALOG)
                mine.asking = 0;
            if (queue[0].cmd == CMD_BLOCK)
                block_asked = -1;
            pop();
            return;
        }
    }
    const struct request *r = &queue[0];
    make(r->cmd, r->data, r->len, r->ext, r->ext_len);
    sending = 1;
    sent_at = now;
    send_some(send);
}

/* ---- as pedal.c ------------------------------------------------------------------------------------------ */

int pedal_kind(int i)
{
    if (i < 0 || i >= CAT_MENUS)
        return -1;
    return pedal.route.menu[i] < CAT_MENUS ? pedal.route.menu[i] : -1;
}

const struct cat_effect *pedal_effect(int i)
{
    const int menu = pedal_kind(i);
    for (int k = 0; menu >= 0 && k < pedal_effects(menu); k++)
        if (pedal_effect_at(menu, k)->id == pedal.id[i])
            return pedal_effect_at(menu, k);
    return 0;
}

int pedal_synced(void)
{
    return pedal.ready && !queued && !sending && !blocks_todo && !want_rig && !asked_rig && tx_at >= tx_len;
}

static int lanes = 1;
static int r_cell(int m) { return pedal.route.cell[m]; }
void pedal_lanes(int n)
{
    if (n != lanes) {
        lanes = n;
        pedal.revision++;
    }
}

static int cost_with(int block, int cell, int cost)
{
    int both = 0, a = 0, b = 0;
    const struct pedal_route *r = &pedal.route;
    const int split_up = lanes > 1 && r->mode != PEDAL_SERIES;
    for (int m = -1; m < CAT_MENUS; m++) {
        int c, at;
        if (m < 0) {
            if (block == -1)
                continue;
            c = cost;
            at = cell;
        } else {
            const struct cat_effect *e = pedal_effect(m);
            if (m == block || !e || !pedal.on[m])
                continue;
            c = e->cost;
            at = r->cell[m];
        }
        if (split_up && at >= 6 && at < 12)
            b += c;
        else if (split_up && at < 6 && at >= r->split && !(r->mode == PEDAL_PARALLEL && at >= r->merge))
            a += c;
        else
            both += c;
    }
    return both + (a > b ? a : b);
}

int pedal_cost(void) { return cost_with(-1, 0, 0); }

int pedal_fits(int menu, int cell, int cost)
{
    const int there = menu >= 0 && r_cell(menu) != 0xff;
    return cost_with(menu < 0 ? -2 : menu, there ? r_cell(menu) : cell, cost) <= 100;
}

/* ---- commands -------------------------------------------------------------------------------------------- */

static struct request *last_pending(uint32_t op, int a, int b)
{
    struct request *last = queued > (sending ? 1 : 0) ? &queue[queued - 1] : 0;
    if (last && last->cmd == CMD_EDIT && get32(last->data) == op && (int)get32(last->data + 4) == a && (int)get32(last->data + 8) == b)
        return last;
    return 0;
}

void pedal_on(int b, int on)
{
    pedal.on[b] = (uint8_t)on;
    turned_on = on ? b + 1 : 0;
    turned_at = now;
    touched();
    edit(OP_ON, b, on != 0, 0, 0, 0);
}

void pedal_model(int b, const struct cat_effect *e)
{
    const int menu = pedal_kind(b), at = menu < 0 ? -1 : index_of(menu, e);
    if (at < 0)
        return;
    if (!pedal.present[b])
        pedal.on[b] = 1;
    pedal.id[b] = e->id;
    pedal.present[b] = 1;
    defaults(b);
    touched();
    edit(OP_REPLACE, b, menu, at, 0, 0);
    read_rig_in(SETTLE_MS);
}

void pedal_knob(int b, int knob, float value)
{
    const struct cat_effect *e = pedal_effect(b);
    if (pedal.knob[b][knob] == value)
        return;
    pedal.knob[b][knob] = value;
    for (int k = 0; e && k < e->nparams; k++)
        if (e->params[k].knob == knob && e->params[k].sync >> 4 == 2)
            read_rig_in(SETTLE_MS), blocks_todo |= 1 << b, gen_valid = 0;    /* the synced value turns into a division, or back */
    touched();
    struct request *last = last_pending(OP_PARAM, b, knob);
    if (last) {
        uint32_t bits;
        memcpy(&bits, &value, 4);
        put32(last->data + 16, bits);            /* the finger still moves: only the last value counts */
        return;
    }
    edit(OP_PARAM, b, knob, 0, value, 0);
}

void pedal_order(const uint8_t order[CAT_MENUS])
{
    if (!memcmp(pedal.order, order, CAT_MENUS))
        return;
    memcpy(pedal.order, order, CAT_MENUS);     /* the places are the route's; nothing to tell */
    pedal.revision++;
}

int pedal_add(int menu, int cell, const struct cat_effect *e)
{
    int b = 0, at = index_of(menu, e);
    while (b < CAT_MENUS && pedal.route.menu[b] < CAT_MENUS)
        b++;
    if (!pedal.routed || b == CAT_MENUS || at < 0)
        return -1;
    pedal.route.menu[b] = (uint8_t)menu;
    pedal.route.cell[b] = (uint8_t)cell;
    pedal.present[b] = 1;
    pedal.on[b] = 1;
    pedal.id[b] = e->id;
    defaults(b);
    touched();
    edit(OP_PLACE, cell, menu, at, 0, 0);
    read_rig_in(SETTLE_MS);
    return b;
}

void pedal_remove(int b)
{
    if (pedal_kind(b) < 0)
        return;
    pedal.route.cell[b] = pedal.route.menu[b] = 0xff;
    pedal.present[b] = 0;
    pedal.id[b] = PEDAL_NONE;
    touched();
    edit(OP_REMOVE, b, 0, 0, 0, 0);
    read_rig_in(SETTLE_MS);
}

/* the cells of `r` over the present ones: the moves, each swapping with whoever is in the cell, that bring them there */
void pedal_set_route(const struct pedal_route *r)
{
    struct pedal_route now_ = pedal.route;
    if (!memcmp(&pedal.route, r, sizeof *r))
        return;
    if (r->mode != now_.mode || r->split != now_.split || r->merge != now_.merge)
        edit(OP_ROUTE, r->mode, r->split, r->merge, 0, 0);
    for (int k = 0; k < 6; k++)
        if (r->joint[k] != now_.joint[k]) {
            struct request *last = last_pending(OP_JOINT, k, 0);
            if (last)
                put32(last->data + 8, r->joint[k]);
            else
                edit(OP_JOINT, k, r->joint[k], 0, 0, 0);
        }
    for (int b = 0; b < CAT_MENUS; b++)
        if (now_.cell[b] != 0xff && r->cell[b] == 0xff)
            edit(OP_REMOVE, b, 0, 0, 0, 0);
    for (int guard = 0; guard < 2 * CAT_MENUS; guard++) {
        int b = 0;
        while (b < CAT_MENUS && (now_.cell[b] == 0xff || r->cell[b] == 0xff || now_.cell[b] == r->cell[b]))
            b++;
        if (b == CAT_MENUS)
            break;
        for (int o = 0; o < CAT_MENUS; o++)
            if (o != b && now_.cell[o] == r->cell[b])
                now_.cell[o] = now_.cell[b];
        now_.cell[b] = r->cell[b];
        edit(OP_MOVE, b, r->cell[b], 0, 0, 0);
    }
    pedal.route = *r;
    touched();
    read_rig_in(SETTLE_MS);
}

void pedal_select(int preset)
{
    uint8_t d[4];
    put32(d, (uint32_t)preset);
    push(CMD_LOAD, d, 4, 1);
    read_rig_in(SETTLE_MS);
}

void pedal_save(void)
{
    if (!pedal_synced())                /* it could write another preset over this one */
        return;
    edit(OP_NAME, 0, 0, 0, 0, pedal.name);
    edit(OP_SAVE, pedal.preset, 0, 0, 0, 0);
}
#endif
