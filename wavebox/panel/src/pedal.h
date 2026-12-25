/*
 * A GP-150 vista daqui: o preset em uso, o que muda nele e os comandos de edição, pelo protocolo do Valeton Suite
 * (docs/gp150/suite_protocol.md do waveod). Sem Arduino nem BLE: quem chama entrega os pacotes recebidos e dá a
 * função que envia. Tudo na mesma tarefa.
 */
#pragma once
#include <stdint.h>
#include "catalog.h"

#define PEDAL_PRESETS 200
#define PEDAL_NAME    32
#define PEDAL_PACKET  150
#define PEDAL_FILE    32000             /* o maior efeito que cabe nela, em partes */
#define PEDAL_NONE    0x06000003u       /* o id de "nenhum efeito" */

#ifdef __cplusplus
extern "C" {
#endif

enum pedal_job { JOB_NONE, JOB_SLOTS, JOB_WRITE, JOB_RESTART };

enum pedal_mode { PEDAL_SERIES, PEDAL_PARALLEL, PEDAL_DUAL };

struct pedal_route {                /* a struct gp_route_view dela (ui/gp150/gp_app.h) */
    uint8_t mode, split, merge, zero;
    uint8_t joint[6], zero2[2];     /* balance, nível A, nível B, mix, pan A, pan B */
    uint8_t cell[CAT_MENUS];        /* por bloco: 0..5 a linha 1, 6..11 a linha 2; 0xff = fora da cadeia */
    uint8_t menu[CAT_MENUS];        /* por bloco: o tipo; 0xff = livre */
};

struct pedal {
    int linked;                         /* há conexão */
    int ready;                          /* o preset em uso foi lido */
    uint32_t revision;                  /* muda a cada mudança abaixo */
    int preset, changed;                /* de 0; 1 = há o que salvar */
    char name[PEDAL_NAME];
    uint8_t order[CAT_MENUS], on[CAT_MENUS];
    uint32_t id[CAT_MENUS];
    uint8_t present[CAT_MENUS];         /* o bloco está na cadeia; sem ele, id = PEDAL_NONE */
    float knob[CAT_MENUS][CAT_KNOBS];
    char names[PEDAL_PRESETS][13];
    int refused;                        /* a pedaleira recusou ligar este bloco (menu + 1); quem mostra zera */
    int saved;                          /* ela confirmou que salvou; quem mostra zera */
    int lost;                           /* um comando ficou sem resposta; quem mostra zera */
    uint32_t effects;                   /* muda quando a lista dos efeitos instalados muda */
    enum pedal_job job;                 /* a instalação em curso */
    int percent;
    const char *error;                  /* por que a última falhou; "" = deu certo */
    int redial;                         /* a conexão está de pé, mas ninguém responde: quem conecta a refaz, e zera */
    int restart_due;                    /* há efeitos gravados que só aparecem depois de reiniciar */
    int routed;                         /* é a wavebox: os índices acima são blocos, não menus (a pedaleira: menus) */
    struct pedal_route route;
};

extern struct pedal pedal;

typedef int (*pedal_send)(const uint8_t *packet, int len);      /* 0 = não enviado */

void pedal_linked(int yes, uint32_t now_ms);
void pedal_packet(const uint8_t *packet, int len);
void pedal_poll(uint32_t now_ms, pedal_send send);

void pedal_on(int menu, int on);
void pedal_model(int menu, const struct cat_effect *e);
void pedal_knob(int menu, int knob, float value);       /* a chave de sync muda também o valor que ela comanda */
void pedal_order(const uint8_t order[CAT_MENUS]);
/* Na wavebox os `menu` das funções acima e os índices de struct pedal são blocos; na pedaleira, menus. */
int pedal_kind(int i);                                   /* o menu do índice; -1 = bloco livre */
void pedal_set_route(const struct pedal_route *r);
int pedal_add(int menu, int cell, const struct cat_effect *e);  /* só na box: o bloco que ficou, -1 = sem lugar */
void pedal_remove(int block);                            /* só na box */
void pedal_select(int preset);
void pedal_save(void);                                   /* no mesmo preset, com o mesmo nome; só com pedal_synced */

/* Instalar um efeito VFX: o container do arquivo .vfx, que tem de durar até pedal.job voltar a JOB_NONE. Ele substitui
   o que tiver o mesmo número e bloco, ou vai para posições livres. Só aparece nas listas depois de pedal_restart(),
   que perde o que não foi salvo no preset. */
void pedal_install(const uint8_t *file, int len);
void pedal_restart(void);

/* os efeitos de um bloco: os de fábrica (catalog.c), depois os instalados */
void pedal_memory(void *room, int size);                /* onde guardar os instalados; antes de conectar */
int pedal_effects(int menu);
const struct cat_effect *pedal_effect_at(int menu, int i);
int pedal_installed(int menu, uint32_t id);
int pedal_own(void);                                     /* a box traz o catálogo todo: sem o de fábrica e sem VFX */
unsigned pedal_lists_read(void);        /* quantas vezes a lista dos efeitos instalados foi lida até o fim */
const struct cat_effect *pedal_effect(int menu);         /* 0 = nenhum, ou desconhecido */
int pedal_synced(void);                  /* nada por ler nem por confirmar: o que está aqui é o que está lá */
int pedal_cost(void);                                    /* custo de DSP do que está ligado */
int pedal_fits(int menu, int cell, int cost);     /* whether the DSP holds that block on at that cost */
void pedal_lanes(int n);                        /* cores the box runs the rows on (2 = DSP by row) */

#ifdef __cplusplus
}
#endif
