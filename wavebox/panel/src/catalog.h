/* Os efeitos que a GP-150 com waveod tem, por menu (PRE WAH DST NS AMP NR CAB EQ MOD DLY RVB VOL). */
#pragma once
#include <stdint.h>

#define CAT_MENUS 12
#define CAT_KNOBS 15

#ifdef __cplusplus
extern "C" {
#endif

struct cat_param {
    const char *name;
    float min, max, step, def;
    uint8_t knob;               /* posição no protocolo */
    uint8_t sync;               /* 0x1N: segue o tempo quando o knob N está ligado; 0x2M: é essa chave */
};
struct cat_effect {
    uint32_t id;
    const char *name, *type;
    const struct cat_param *params;
    uint8_t nparams, cost;      /* custo de DSP: 100 para a cadeia toda */
};
struct cat_menu { const struct cat_effect *effects; int count; };

extern const struct cat_menu cat_menus[CAT_MENUS];

#ifdef __cplusplus
}
#endif
