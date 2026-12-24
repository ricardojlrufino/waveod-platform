/* TONE3000 (docs/tone3000.md): the Studio's flow run by t3k_helper.py, its states passed on to the web editor. */
#pragma once

#include <stdint.h>

/* another flow, its downloads into the NAM folder (ir: the IRs'); 0 = started, else why not */
const char *t3k_begin(int ir);
const char *t3k_fetch(uint32_t model);
void t3k_cancel(void);
void t3k_poll(void);                                        /* from the main loop */
/* the last state, a line of JSON ("" = none) */
const char *t3k_state(uint32_t *len);
