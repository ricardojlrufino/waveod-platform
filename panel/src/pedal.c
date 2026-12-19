#include "pedal.h"
#include <string.h>

enum { T_VFX_WRITE = 0x1000, T_VFX_ABOUT, T_VFX_RESTART, T_VFX_INFO, T_LIST = 0x1010, T_SAVE = 0x1020, T_PRESET = 0x3011, T_ON = 0x3031, T_MODEL = 0x3032, T_KNOB = 0x3033,
       T_ORDER = 0x3034, T_CHANGED = 0x3070, T_ROUTE = 0x3090 };
enum { WRITE = 0, READ = 3 };
enum { NAME_AT = 52, ORDER_AT = 128, RECORDS_AT = 140, RECORD = 68, CHANGED_AT = 1092, PRESET_LEN = 1136 };

#define MENU_NS     3
#define MENU_VOL    11
#define PACKET_HEAD 8
#define HEAD        12
#define DATA_MAX    36
#define ACK_MS      500
#define TRIES       5
#define QUEUE       24
#define SETTLE_MS   250                 /* sem mexer por esse tempo, relê o preset depois de trocar um efeito */
#define ANSWER_MS   4000
#define RESTART_MS  5000                /* ela leva uns 3 s */
#define MUTE_MS     8000                /* ligada e sem o preset por tanto tempo: a conexão não serve */
#define PART_MS     1000                /* entre duas partes de um objeto, no máximo */

#define ROOM        7980                /* uma posição da memória dela */
#define PART_HEAD   80
#define PART_ROOM   (ROOM - PART_HEAD)
#define PARTS       8
#define SLOTS       150
#define INFO_LEN    (HEAD + 24 + 40 * SLOTS)
#define MESSAGE     (HEAD + 4 + ROOM)
#define PIECE       120                 /* da mensagem, em cada pacote */
#define GAP_MS      10                  /* entre dois pacotes; cresce se ela perde alguns */
#define WHOLE_MS    2500                /* ela confirma depois de gravar */
#define ROUNDS      10
#ifdef PEDAL_UART
#define BLOCKS      11                  /* e o CAB (os IRs da box) e o VOL (só na box de catálogo próprio) */
#define FIRST_OWN   10                  /* daqui em diante, só se a box disser que o catálogo é todo dela */
#else
#define BLOCKS      9
#define FIRST_OWN   BLOCKS
#endif

struct pedal pedal = { .error = "" };

static struct request { uint16_t tag; uint8_t op, len, data[DATA_MAX]; } queue[QUEUE];
static int queued, tries;
static uint8_t seq;
static uint32_t sent_at, now;
static int acks;
static uint8_t ack[16];
static uint8_t object[HEAD + 20 * PEDAL_PRESETS];
static int have;                        /* bytes do objeto que está chegando; -1 = nenhum */
static uint8_t object_seq;              /* o número do último: um salto = um objeto perdido */
static uint32_t part_at;
static int want_preset, want_list, asked_preset, asked_list, stale;
static int turned_on;                  /* o último bloco ligado aqui (menu + 1), e quando */
static uint32_t turned_at, want_at, asked_at, list_at, heard_at;

/* gate, pre, wah, drive, amp, eq, mod, delay, reverb: a numeração dos efeitos VFX */
static const uint8_t menu_of[BLOCKS] = { 5, 0, 1, 2, 4, 7, 8, 9, 10,
#ifdef PEDAL_UART
                                         6, 11,
#endif
};

static struct {                         /* a instalação */
    const uint8_t *file;
    int len, parts, part;
    uint8_t slot[PARTS];
    uint8_t *message;                   /* MESSAGE bytes */
    int size, at, rounds, gap;          /* a mensagem em envio; size 0 = nenhuma */
    uint8_t seq;
    uint32_t sent_at, asked_at;
    uint8_t *info;                      /* a resposta com as posições, INFO_LEN bytes, e as partes que já chegaram: ela é */
    uint8_t got[INFO_LEN / PIECE + 1];  /* longa, e o que se perde numa vez vem na seguinte */
    int asked;                          /* vezes que as posições foram pedidas */
    int restarting;                     /* ela respondeu que vai reiniciar */
} job;

static struct {                         /* os efeitos instalados, lidos um a um */
    char *room;
    int size, used;
    const struct cat_effect *(*list)[SLOTS], *(*found)[SLOTS];       /* por menu */
    int count[CAT_MENUS], nfound[CAT_MENUS];
    int own;                            /* a box não tem efeitos de fábrica: as listas dela são o catálogo */
    int block, index;                   /* o pedido em curso; block BLOCKS = lidos, -1 = falta começar */
    int waiting, tries;
    uint32_t asked_at;
} mine;

static uint8_t crc8(const uint8_t *p, int n)
{
    uint8_t c = 0;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++)
            c = (uint8_t)(c & 0x80 ? c << 1 ^ 0x31 : c << 1);
    }
    return c;
}

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t get32(const uint8_t *p) { return get16(p) | (uint32_t)get16(p + 2) << 16; }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }
static float get_float(const uint8_t *p) { uint32_t v = get32(p); float f; memcpy(&f, &v, 4); return f; }

/* ---- envio: um pedido por vez, repetido até a confirmação ------------------------------------------------ */

static void read_preset_in(uint32_t ms) { want_preset = 1; want_at = now + ms; }

static void push(int op, unsigned tag, const uint8_t *data, int len)
{
    if (!pedal.linked)
        return;
    if (queued == QUEUE) {              /* não acontece tocando a tela; se acontecer, vale o que a pedaleira tem */
        read_preset_in(0);
        return;
    }
    struct request *r = &queue[queued++];
    r->op = (uint8_t)op;
    r->tag = (uint16_t)tag;
    r->len = (uint8_t)len;
    if (len)
        memcpy(r->data, data, (size_t)len);
    if (op == WRITE)
        stale = 1;
}

static void pop(void)
{
    memmove(queue, queue + 1, sizeof queue[0] * (size_t)--queued);
    tries = 0;
}

static int writes_waiting(void)
{
    for (int i = 0; i < queued; i++)
        if (queue[i].op == WRITE)
            return 1;
    return 0;
}

static int packet(uint8_t *p, const uint8_t *data, int n, uint8_t number)
{
    p[0] = 0x7f;
    p[2] = (uint8_t)(n & 0x7f);
    p[3] = (uint8_t)(n >> 7);
    p[4] = p[5] = p[7] = 0;
    p[6] = number;
    if (n)
        memcpy(p + PACKET_HEAD, data, (size_t)n);
    p[1] = crc8(p + 2, PACKET_HEAD - 2 + n) & 0x7f;
    return PACKET_HEAD + n;
}

static void job_poll(pedal_send send);
static void mine_poll(void);

void pedal_poll(uint32_t now_ms, pedal_send send)
{
    uint8_t out[PACKET_HEAD + HEAD + DATA_MAX];
    now = now_ms;
    if (!pedal.linked)
        return;
    while (acks) {
        if (!send(out, packet(out, 0, 0, ack[0])))
            return;
        memmove(ack, ack + 1, (size_t)--acks);
    }
    if (have > 0 && now - part_at > PART_MS) {          /* faltou o fim */
        have = -1;
        read_preset_in(0);
    }
    if (pedal.ready) {
        heard_at = now;
    } else if (now - heard_at > MUTE_MS) {              /* ela foi reiniciada por lá */
        heard_at = now;
        pedal.redial = 1;
    }
    job_poll(send);
    if (job.size || !pedal.linked)                       /* ela junta uma mensagem por vez */
        return;
    if ((asked_preset && now - asked_at > ANSWER_MS) || (want_preset && (int32_t)(now - want_at) >= 0 && !queued)) {
        static const uint8_t active[3] = { 0xff, 0xff, 1 };
        want_preset = 0;
        asked_preset = 1;
        asked_at = now;
        stale = 0;
        push(READ, T_PRESET, active, sizeof active);
    } else if (pedal.ready && !queued && !asked_preset &&
               (want_list || (asked_list && now - list_at > ANSWER_MS))) {
        want_list = 0;
        asked_list = 1;
        list_at = now;
        push(READ, T_LIST, 0, 0);
    } else if (pedal.ready && !queued && !asked_preset && !asked_list && !pedal.job) {
        mine_poll();
    }
    if (!queued || (tries && now - sent_at < ACK_MS))
        return;
    if (tries == TRIES) {
        if (queue[0].op == WRITE) {
            pedal.lost = 1;
            read_preset_in(0);
        }
        pop();
        return;
    }
    const struct request *r = &queue[0];
    uint8_t o[HEAD + DATA_MAX] = { 1, 0, (uint8_t)(HEAD - 4 + r->len), 0, r->op, (uint8_t)(r->tag >> 12),
                                   (uint8_t)r->tag, (uint8_t)(r->tag >> 8), (uint8_t)r->tag, (uint8_t)(r->tag >> 8),
                                   (uint8_t)(r->op == WRITE ? r->len + 4 : 2), 0 };
    memcpy(o + HEAD, r->data, r->len);
    o[1] = crc8(o + 4, HEAD - 4 + r->len);
    if (!tries)
        seq = (uint8_t)(seq % 127 + 1);
    if (send(out, packet(out, o, HEAD + r->len, seq))) {
        tries++;
        sent_at = now;
    }
}

/* ---- instalar um efeito ---------------------------------------------------------------------------------- */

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
    job.size = 0;
    pedal.revision++;
}

/* a parte k do efeito, ou ele inteiro quando cabe numa posição */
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

static void write_part(void)
{
    uint8_t *m = job.message;
    int n = part_of(job.part, m + HEAD + 4) + 4, body = HEAD - 4 + n;
    const uint8_t head[HEAD + 4] = { 1, 0, (uint8_t)body, (uint8_t)(body >> 8), WRITE, T_VFX_WRITE >> 12,
        (uint8_t)T_VFX_WRITE, T_VFX_WRITE >> 8, (uint8_t)T_VFX_WRITE, T_VFX_WRITE >> 8, (uint8_t)(n + 4),
        (uint8_t)((n + 4) >> 8), job.slot[job.part], 0, 0, 0 };
    memcpy(m, head, sizeof head);
    m[1] = crc8(m + 4, body);
    job.size = HEAD + n;
    job.at = job.rounds = 0;
    job.seq = seq = (uint8_t)(seq % 127 + 1);
}

void pedal_install(const uint8_t *file, int len)
{
    if (pedal.job || !job.message)
        return;
    if (!pedal.ready) {
        job_end("Conecte a pedaleira primeiro");
        return;
    }
    if (len < 128 || len > PEDAL_FILE || memcmp(file, "VFX", 4) || get32(file + 8) != (uint32_t)len || file[34] >= BLOCKS) {
        job_end("O arquivo não é um efeito da GP-150");
        return;
    }
    job.file = file;
    job.len = len;
    job.parts = len <= ROOM ? 1 : (len + PART_ROOM - 1) / PART_ROOM;
    job.part = job.size = job.asked = 0;
    memset(job.got, 0, sizeof job.got);
    job.gap = GAP_MS;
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
    job.restarting = 0;
    push(WRITE, T_VFX_RESTART, (const uint8_t *)"VFXR", 4);
}

static void job_poll(pedal_send send)
{
    if (pedal.job == JOB_SLOTS && !queued && (!job.asked || now - job.asked_at > ANSWER_MS / 2)) {
        if (job.asked++ == 6) {
            job_end("Atualize o waveOD da pedaleira");
            return;
        }
        job.asked_at = now;
        push(READ, T_VFX_INFO, 0, 0);
    }
    if (pedal.job == JOB_RESTART && now - job.asked_at > (job.restarting ? RESTART_MS : 2 * ANSWER_MS)) {
        if (!job.restarting) {
            job_end("A pedaleira não reiniciou");
        } else {                        /* o módulo Bluetooth dela segura a conexão, e ela volta sem saber que há uma */
            pedal.redial = 1;
            pedal_linked(0, now);
            return;
        }
    }
    if (pedal.job != JOB_WRITE || queued)
        return;
    if (!job.size)
        write_part();
    if (job.at >= job.size) {           /* tudo enviado: a confirmação, depois a resposta */
        if (now - job.sent_at < WHOLE_MS)
            return;
        if (++job.rounds == ROUNDS) {
            job_end("A pedaleira não respondeu");
            return;
        }
        job.at = 0;                     /* de novo, com o mesmo número: ela completa o que faltou */
        job.gap = job.gap < 40 ? job.gap * 3 / 2 : job.gap;
    }
    if (now - job.sent_at < (uint32_t)job.gap)
        return;
    uint8_t p[PACKET_HEAD + PIECE];
    int n = job.size - job.at < PIECE ? job.size - job.at : PIECE;
    int len = packet(p, job.message + job.at, n, job.seq);
    p[2] = (uint8_t)(job.size & 0x7f);
    p[3] = (uint8_t)(job.size >> 7);
    p[4] = (uint8_t)(job.at & 0x7f);
    p[5] = (uint8_t)(job.at >> 7);
    p[7] = (uint8_t)(job.at / PIECE);
    p[1] = crc8(p + 2, len - 2) & 0x7f;
    if (!send(p, len))
        return;
    job.at += n;
    job.sent_at = now;
    int percent = (job.part * PART_ROOM + (job.rounds ? job.size : job.at)) * 100 / job.len;
    pedal.percent = percent > 99 ? 99 : percent;
}

/* o que há em cada posição: as deste mesmo efeito, da mais baixa para cima, e depois as livres */
static void take_info(const uint8_t *p, int n)
{
    int slots = n < 24 ? 0 : (n - 24) / 40, found = 0;
    if (pedal.job != JOB_SLOTS || !slots)
        return;
    /* o alvo que ela diz é o do efeito; a TV box (vfx-arm64) também guarda o da GP-150 e o converte ao reiniciar */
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
    if (pedal.job != JOB_WRITE || !job.size || n < 4 || get16(p + 2) != job.slot[job.part])
        return;
    if (get16(p)) {
        job_end(get16(p) < sizeof why / sizeof *why ? why[get16(p)] : "A pedaleira recusou o efeito");
        return;
    }
    job.size = 0;
    if (++job.part < job.parts)
        return;
    pedal.percent = 100;
    pedal.restart_due = 1;
    job_end("");
}

/* ---- os efeitos instalados: do último do bloco para trás, até o primeiro de fábrica ------------------------ */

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
    const int lists = (int)sizeof *mine.list * CAT_MENUS;
    if (!room || size < MESSAGE + INFO_LEN + 2 * lists + 32)
        return;
    mine.room = room;
    mine.size = size;
    mine.used = 0;
    job.message = mine_take(MESSAGE);
    job.info = mine_take(INFO_LEN);
    mine.list = mine_take(lists);
    mine.found = mine_take(lists);
    mine.room += mine.used;             /* o resto é dos efeitos */
    mine.size -= mine.used;
    mine.used = 0;
}

static unsigned lists_read;

static void mine_start(void)
{
    mine.block = mine.waiting = mine.tries = 0;
    mine.index = 0xffff;                /* só para saber quantos há */
    mine.used = 0;
    mine.own = 0;
    memset(mine.nfound, 0, sizeof mine.nfound);
    memset(mine.count, 0, sizeof mine.count);           /* a memória deles vai ser usada de novo */
    pedal.effects++;
}

static void mine_poll(void)
{
    if (mine.block >= BLOCKS || !mine.room || (mine.waiting && now - mine.asked_at < ANSWER_MS / 2))
        return;
    if (mine.block < 0)
        mine_start();
    if (mine.waiting && ++mine.tries == 3) {
        mine.block = BLOCKS;            /* um waveod sem efeitos VFX */
        return;
    }
    const uint8_t d[4] = { (uint8_t)mine.block, 0, (uint8_t)mine.index, (uint8_t)(mine.index >> 8) };
    mine.waiting = 1;
    mine.asked_at = now;
    push(READ, T_VFX_ABOUT, d, sizeof d);
}

/* o texto em p, guardado; p passa dele. 0 = não há texto, ou memória */
static const char *mine_text(const uint8_t **p, const uint8_t *end)
{
    const uint8_t *z = memchr(*p, 0, (size_t)(end - *p));
    char *to = z ? mine_take((int)(z - *p) + 1) : 0;
    if (to) {
        memcpy(to, *p, (size_t)(z - *p) + 1);
        *p = z + 1;
    }
    return to;
}

static const struct cat_effect *read_about(const uint8_t *p, const uint8_t *end)
{
    struct cat_effect *e = mine_take(sizeof *e);
    if (!e || end - p < 8 || p[6] > CAT_KNOBS)
        return 0;
    struct cat_param *k = mine_take((int)sizeof *k * (p[6] + 1));
    if (!k)
        return 0;
    e->id = get32(p);
    e->cost = p[5];
    e->nparams = p[6];
    e->params = k;
    p += 8;
    if (!(e->name = mine_text(&p, end)) || !(e->type = mine_text(&p, end)))
        return 0;
    for (int i = 0; i < e->nparams; i++) {
        if (!(k[i].name = mine_text(&p, end)) || end - p < 21)
            return 0;
        k[i].min = get_float(p);
        k[i].max = get_float(p + 4);
        k[i].step = get_float(p + 8);
        k[i].def = get_float(p + 12);
        k[i].knob = p[16];
        k[i].sync = (uint8_t)((p[18] & 1) && p[19] < CAT_KNOBS ? 0x10 | p[19] : 0);
        if (p[16] >= CAT_KNOBS || !(k[i].step > 0) || !(k[i].max >= k[i].min))
            return 0;
        const uint8_t *z = memchr(p + 20, 0, (size_t)(end - p - 20));   /* a unidade escrita; depois, nomes de opções */
        if (!z || z + 1 >= end)
            return 0;
        int options = z[1];
        for (p = z + 2; options--; p = z + 1)
            if (p >= end || !(z = memchr(p, 0, (size_t)(end - p))))
                return 0;
    }
    for (int i = 0; i < e->nparams; i++)                /* a chave que cada um segue */
        for (int s = 0; k[i].sync >> 4 == 1 && s < e->nparams; s++)
            if (k[s].knob == (k[i].sync & 15) && !k[s].sync)
                k[s].sync = (uint8_t)(0x20 | k[i].knob);
    return e;
}

static void take_about(const uint8_t *p, int n)
{
    if (!mine.waiting || mine.block < 0 || mine.block >= BLOCKS || n < 8 || p[0] != mine.block || get16(p + 2) != mine.index)
        return;
    int menu = menu_of[mine.block], more;
    mine.waiting = mine.tries = 0;
    if ((p[1] & 2) && !mine.own) {
        mine.own = 1;
        pedal.effects++;
    }
    if (mine.index == 0xffff) {
        mine.index = get16(p + 4);
        more = mine.index > 0;
    } else {
        more = p[1] & 1;                /* um de fábrica: os instalados acabaram */
        if (more && mine.nfound[menu] < SLOTS) {
            const struct cat_effect *e = read_about(p + 8, p + n);
            if (e)
                mine.found[menu][mine.nfound[menu]++] = e;
        }
        more = more && mine.index > 0;
    }
    if (more) {
        mine.index--;
        return;
    }
    mine.index = 0xffff;
    if (++mine.block < (mine.own ? BLOCKS : FIRST_OWN))
        return;
    mine.block = BLOCKS;
    for (int m = 0; m < CAT_MENUS; m++)
        for (int i = mine.nfound[m]; i--; )
            mine.list[m][mine.count[m]++] = mine.found[m][i];
    lists_read++;
    pedal.effects++;
}

static int factory_effects(int menu) { return mine.own ? 0 : cat_menus[menu].count; }

int pedal_own(void) { return mine.own; }

/* quantas vezes a lista dos efeitos da box foi lida até o fim (a desistência de um waveod sem efeitos não conta) */
unsigned pedal_lists_read(void) { return lists_read; }

int pedal_effects(int menu) { return factory_effects(menu) + mine.count[menu]; }

const struct cat_effect *pedal_effect_at(int menu, int i)
{
    int factory = factory_effects(menu);
    return i < 0 || i >= pedal_effects(menu) ? 0 : i < factory ? &cat_menus[menu].effects[i] : mine.list[menu][i - factory];
}

int pedal_installed(int menu, uint32_t id)
{
    for (int i = 0; i < mine.count[menu]; i++)
        if (mine.list[menu][i]->id == id)
            return 1;
    return 0;
}

/* ---- o que chega ----------------------------------------------------------------------------------------- */

static void defaults(int menu)
{
    const struct cat_effect *e = pedal_effect(menu);
    memset(pedal.knob[menu], 0, sizeof pedal.knob[menu]);
    for (int k = 0; e && k < e->nparams; k++)
        pedal.knob[menu][e->params[k].knob] = e->params[k].def;
}

static int order_ok(const uint8_t *p)
{
    unsigned seen = 0;
    for (int i = 0; i < CAT_MENUS; i++)
        seen |= p[i] < CAT_MENUS ? 1u << p[i] : 0;
    return seen == (1u << CAT_MENUS) - 1;
}

/* o efeito Volume tem o mesmo id de "nenhum": vale a ordem, em que os ausentes vêm no fim, por menu, e o N->S é
   sempre um deles */
static void find_volume(void)
{
    int at = 0;
    if (pedal.routed) {                 /* a box diz quais blocos há */
        for (int b = 0; b < CAT_MENUS; b++)
            pedal.present[b] = pedal.route.menu[b] < CAT_MENUS;
        return;
    }
    while (pedal.order[at] != MENU_NS && pedal.order[at] != MENU_VOL)
        at++;
    pedal.present[MENU_VOL] = pedal.order[at] == MENU_VOL;
}

static void take_preset(const uint8_t *o)
{
    if (writes_waiting() || (asked_preset && stale)) {          /* de antes do que já mudou aqui */
        asked_preset = 0;
        read_preset_in(SETTLE_MS);
        return;
    }
    if (!order_ok(o + ORDER_AT))
        return;
    asked_preset = 0;
    pedal.preset = (int)get32(o + 12);
    memcpy(pedal.name, o + NAME_AT, PEDAL_NAME);
    pedal.name[PEDAL_NAME - 1] = 0;
    memcpy(pedal.order, o + ORDER_AT, CAT_MENUS);
    for (int m = 0; m < CAT_MENUS; m++) {
        const uint8_t *r = o + RECORDS_AT + RECORD * m;
        pedal.on[m] = r[0] != 0;
        pedal.id[m] = get32(r + 4);
        for (int k = 0; k < CAT_KNOBS; k++)
            pedal.knob[m][k] = get_float(r + 8 + 4 * k);
        pedal.present[m] = pedal.id[m] != PEDAL_NONE;
    }
    find_volume();
    pedal.changed = o[CHANGED_AT] != 0;
    pedal.ready = 1;
}

static void take(const uint8_t *o, int len)
{
    const uint8_t *p = o + HEAD;
    int n = len - HEAD;
    if (len < 8 || o[0] != 1 || get16(o + 2) != len - 4 || crc8(o + 4, len - 4) != o[1])
        return;
    pedal.revision++;
    if (get16(o + 4) == T_SAVE) {       /* o único com cabeçalho de 8 bytes */
        pedal.saved = 1;
        want_list = 1;
        return;
    }
    if (n < 0)
        return;
    switch (get16(o + 6)) {
    case T_PRESET:
        if (len == PRESET_LEN && get32(o + 12) < 1000u)
            take_preset(o);
        break;
    case T_LIST:
        asked_list = 0;
        for (int i = 0; i < PEDAL_PRESETS && 20 * (i + 1) <= n; i++) {
            memcpy(pedal.names[i], p + 20 * i + 4, 12);
            pedal.names[i][12] = 0;
        }
        break;
    case T_ON:
        if (n >= 2 && p[0] < CAT_MENUS) {
            if (turned_on == p[0] + 1 && !p[1] && now - turned_at < 2000)
                pedal.refused = p[0] + 1;
            pedal.on[p[0]] = p[1] != 0;
        }
        break;
    case T_MODEL:
        if (n >= 5 && p[4] < CAT_MENUS) {
            pedal.id[p[4]] = get32(p);
            if (pedal.routed)
                find_volume();
            else if (p[4] != MENU_VOL)
                pedal.present[p[4]] = pedal.id[p[4]] != PEDAL_NONE;
            defaults(p[4]);
            read_preset_in(SETTLE_MS);
        }
        break;
    case T_VFX_INFO:
        take_info(p, n);
        break;
    case T_VFX_WRITE:
        take_written(p, n);
        break;
    case T_VFX_RESTART:
        job.restarting = n >= 2 && !get16(p);
        break;
    case T_VFX_ABOUT:
        take_about(p, n);
        break;
    case T_KNOB:
        if (n >= 10 && p[8] < CAT_MENUS && p[9] < CAT_KNOBS) {
            for (int i = 0; i < queued; i++)            /* já há um valor mais novo a caminho */
                if (queue[i].tag == T_KNOB && queue[i].data[8] == p[8] && queue[i].data[9] == p[9])
                    return;
            pedal.knob[p[8]][p[9]] = get_float(p + 4);
        }
        break;
    case T_ORDER:
        if (n >= CAT_MENUS && order_ok(p))
        {
            memcpy(pedal.order, p, CAT_MENUS);
            find_volume();
        }
        break;
    case T_ROUTE:
        if (n >= (int)sizeof pedal.route && !writes_waiting()) {
            memcpy(&pedal.route, p, sizeof pedal.route);
            pedal.routed = 1;
            find_volume();
        }
        break;
    case T_CHANGED:
        if (n >= 1)
            pedal.changed = p[0] != 0;
        break;
    }
}

void pedal_packet(const uint8_t *p, int len)
{
    if (len < PACKET_HEAD || p[0] != 0x7f || (crc8(p + 2, len - 2) & 0x7f) != p[1])
        return;
    int total = p[2] | p[3] << 7, offset = p[4] | p[5] << 7, n = len - PACKET_HEAD;
    if (!total) {
        if (job.size && p[6] == job.seq) {
            job.at = job.size;          /* falta a resposta; sem ela, WHOLE_MS depois vai de novo */
            job.sent_at = now;
        } else if (queued && tries && p[6] == seq) {
            pop();
        }
        return;
    }
    if (total == INFO_LEN) {
        if (pedal.job != JOB_SLOTS || offset % PIECE || offset + n > total || (n < PIECE && offset + n < total))
            return;
        memcpy(job.info + offset, p + PACKET_HEAD, (size_t)n);
        job.got[offset / PIECE] = 1;
        if (offset + n == total && acks < (int)sizeof ack)
            ack[acks++] = p[6];
        object_seq = p[6];
        job.asked_at = now;             /* ainda vem mais */
        for (int i = 0; i * PIECE < total; i++)
            if (!job.got[i])
                return;
        memset(job.got, 0, sizeof job.got);
        take(job.info, total);
        return;
    }
    if (total > (int)sizeof object || offset + n > total)
        return;
    if (!offset) {
        if (object_seq && p[6] != object_seq && p[6] != object_seq % 127 + 1)
            read_preset_in(SETTLE_MS);
        object_seq = p[6];
        have = 0;
    }
    part_at = now;
    if (offset != have) {               /* uma parte perdida: o objeto não serve mais */
        if (offset > have) {
            have = -1;
            read_preset_in(SETTLE_MS);
        }
        return;
    }
    memcpy(object + offset, p + PACKET_HEAD, (size_t)n);
    have += n;
    if (have < total)
        return;
    if (acks < (int)sizeof ack)
        ack[acks++] = p[6];
    have = -1;
    take(object, total);
}

void pedal_linked(int yes, uint32_t now_ms)
{
    if (pedal.linked == yes)
        return;
    now = now_ms;
    pedal.linked = yes;
    pedal.ready = 0;
    pedal.revision++;
    queued = tries = acks = asked_preset = asked_list = stale = 0;
    if (pedal.job == JOB_RESTART && !yes) {
        pedal.restart_due = 0;
        job_end("");
    } else if (pedal.job) {
        job_end("A conexão com a pedaleira caiu");
    }
    heard_at = now;
    mine.block = -1;                    /* ela pode ter reiniciado com outros */
    mine.waiting = 0;
    have = -1;
    object_seq = 0;
    want_list = 1;
    pedal.routed = 0;
#ifdef PEDAL_UART                       /* só o waveod-box, pelo cabo: antes do preset, que já vem por bloco */
    if (yes)
        push(READ, T_ROUTE, 0, 0);
#endif
    read_preset_in(0);
}

/* ---- comandos -------------------------------------------------------------------------------------------- */

int pedal_kind(int i)
{
    if (i < 0 || i >= CAT_MENUS)
        return -1;
    if (!pedal.routed)
        return i;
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
    return pedal.ready && !queued && !want_preset && !asked_preset && have <= 0;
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

/* The DSP with `block` (at `cell`) on at `cost`; block -1: as it is, -2: one more. A box that runs the two rows on two
   cores counts what they share plus the heavier one, as gp_app.c does. */
static int cost_with(int block, int cell, int cost)
{
    int both = 0, a = 0, b = 0;
    const struct pedal_route *r = &pedal.route;
    const int split_up = lanes > 1 && pedal.routed && r->mode != PEDAL_SERIES;
    for (int m = -1; m < CAT_MENUS; m++) {
        int c, at;
        if (m < 0) {                            /* the one asked about */
            if (block == -1)
                continue;
            c = cost;
            at = cell;
        } else {
            const struct cat_effect *e = pedal_effect(m);
            if (m == block || !e || !pedal.on[m])
                continue;
            c = e->cost;
            at = pedal.routed ? r->cell[m] : 0;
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
    const int there = menu >= 0 && pedal.routed && r_cell(menu) != 0xff;
    return cost_with(menu < 0 ? -2 : menu, there ? r_cell(menu) : cell, cost) <= 100;
}

static void touched(void)
{
    pedal.changed = 1;
    pedal.revision++;
}

void pedal_on(int menu, int on)
{
    const uint8_t d[4] = { (uint8_t)menu, (uint8_t)on, 0, 0 };
    pedal.on[menu] = (uint8_t)on;
    turned_on = on ? menu + 1 : 0;
    turned_at = now;
    touched();
    push(WRITE, T_ON, d, sizeof d);
}

void pedal_model(int menu, const struct cat_effect *e)
{
    uint8_t d[8] = { 0 };
    if (pedal.routed) {                 /* `menu` é um bloco */
        d[5] = pedal.route.menu[menu];
        d[6] = pedal.route.cell[menu];
    }
    if (!pedal.present[menu])
        pedal.on[menu] = 1;             /* um bloco novo entra ligado; se não couber, a releitura corrige */
    pedal.id[menu] = e->id;
    pedal.present[menu] = 1;
    defaults(menu);
    touched();
    put32(d, e->id);
    d[4] = (uint8_t)menu;
    push(WRITE, T_MODEL, d, sizeof d);
    read_preset_in(SETTLE_MS);          /* o lugar do bloco novo e os valores são os dela */
}

void pedal_knob(int menu, int knob, float value)
{
    uint8_t d[12] = { 0 };
    uint32_t bits, id = pedal.id[menu];
    const struct cat_effect *e = pedal_effect(menu);
    if (pedal.knob[menu][knob] == value)
        return;
    pedal.knob[menu][knob] = value;
    for (int k = 0; e && k < e->nparams; k++)
        if (e->params[k].knob == knob && e->params[k].sync >> 4 == 2)
            read_preset_in(SETTLE_MS);  /* o valor sincronizado passa a ser uma divisão do tempo, ou volta */
    touched();
    for (int i = 0; i < 4; i++)         /* na ida, o efeito vai do byte mais alto ao mais baixo */
        d[i] = (uint8_t)(id >> (24 - 8 * i));
    memcpy(&bits, &value, 4);
    put32(d + 4, bits);
    d[8] = (uint8_t)menu;
    d[9] = (uint8_t)knob;
    struct request *last = queued > (tries ? 1 : 0) ? &queue[queued - 1] : 0;
    if (last && last->op == WRITE && last->tag == T_KNOB && last->data[8] == menu && last->data[9] == knob) {
        memcpy(last->data, d, sizeof d);                /* o dedo ainda anda: só o último valor interessa */
        return;
    }
    push(WRITE, T_KNOB, d, sizeof d);
}

void pedal_order(const uint8_t order[CAT_MENUS])
{
    if (!memcmp(pedal.order, order, CAT_MENUS))
        return;
    memcpy(pedal.order, order, CAT_MENUS);
    touched();
    push(WRITE, T_ORDER, order, CAT_MENUS);
}

int pedal_add(int menu, int cell, const struct cat_effect *e)
{
    int b = 0;
    while (b < CAT_MENUS && pedal.route.menu[b] < CAT_MENUS)
        b++;
    if (!pedal.routed || b == CAT_MENUS)
        return -1;
    pedal.route.menu[b] = (uint8_t)menu;
    pedal.route.cell[b] = (uint8_t)cell;
    pedal.present[b] = 0;               /* pedal_model o liga */
    pedal_model(b, e);
    return b;
}

void pedal_remove(int b)
{
    if (!pedal.routed || pedal_kind(b) < 0)
        return;
    struct pedal_route r = pedal.route;
    r.cell[b] = r.menu[b] = 0xff;
    pedal.present[b] = 0;
    pedal.id[b] = PEDAL_NONE;
    pedal_set_route(&r);
    read_preset_in(SETTLE_MS);
}

void pedal_set_route(const struct pedal_route *r)
{
    if (!pedal.routed || !memcmp(&pedal.route, r, sizeof *r))
        return;
    pedal.route = *r;
    touched();
    struct request *last = queued > (tries ? 1 : 0) ? &queue[queued - 1] : 0;
    if (last && last->op == WRITE && last->tag == T_ROUTE) {
        memcpy(last->data, r, sizeof *r);       /* o dedo ainda anda */
        return;
    }
    push(WRITE, T_ROUTE, (const uint8_t *)r, sizeof *r);
}

void pedal_select(int preset)
{
    const uint8_t d[3] = { (uint8_t)preset, (uint8_t)(preset >> 8), 0 };
    push(READ, T_PRESET, d, sizeof d);  /* ela responde com o preset inteiro, se mudou */
}

void pedal_save(void)
{
    uint8_t d[20] = { 0 };
    if (!pedal_synced())                /* poderia gravar outro preset por cima deste */
        return;
    put32(d, (uint32_t)pedal.preset);
    for (int i = 0; i < 16 && pedal.name[i]; i++)
        d[4 + i] = (uint8_t)pedal.name[i];
    push(WRITE, T_SAVE, d, sizeof d);
}
