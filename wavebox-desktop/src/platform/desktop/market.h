/*
 * The VFX marketplace (fx-studio): the web editor opens the store in the browser; what the person installs there is
 * POSTed to market_helper.py on 127.0.0.1. Its answers are passed on to the web editor. A downloaded effect is written
 * sealed to this computer (vfx.c opens it), so that the file is of no use elsewhere.
 */
#pragma once

#include <stdint.h>
#include "platform/ext_host.h"    /* "open" and the last answer: ext_market_* */

void market_poll(void);                                     /* from the main loop */
void market_stop(void);
