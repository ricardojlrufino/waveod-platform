/* libog.a: the effects of OpenGP150 (GPL-3.0-only) one at a time. 48 kHz. Linking it makes the program GPL to whoever
   receives it. */
#pragma once
#include <stdint.h>

struct og_info { uint32_t id; char menu[8], short_name[8], name[32]; int32_t nparams; };
struct og_param { char name[24]; float min, max, step, def; };
typedef struct og_instance og_instance;

int og_count(void);
int og_info(int i, struct og_info *out);                /* -1: no such effect */
int og_param(int i, int k, struct og_param *out);
og_instance *og_new(int i);                             /* allocates (delay lines and all): not in the audio thread */
void og_free(og_instance *h);
void og_set(og_instance *h, int k, float value);
void og_process(og_instance *h, float *io, int frames, int enabled);    /* interleaved stereo, in place */
