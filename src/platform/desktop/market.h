/*
 * The VFX marketplace (fx-studio): the web editor opens the store in the browser; what the person installs there is
 * POSTed to market_helper.py on 127.0.0.1. Its answers are passed on to the web editor. A downloaded effect is written
 * sealed to this computer (vfx.c opens it), so that the file is of no use elsewhere.
 */
#pragma once

#include <stdint.h>

/* "open", answered with `seq`; 0 = sent, else why not */
const char *market_command(const char *command, uint32_t seq);
void market_poll(void);                                     /* from the main loop */
const char *market_state(uint32_t *len);                    /* the last answer, a line of JSON ("" = none yet) */
void market_stop(void);
