/* TONE3000 (docs/tone3000.md): the Studio's flow run by t3k_helper.py, its states passed on to the web editor. */
#pragma once

#include <stdint.h>
#include "platform/ext_host.h"    /* begin, fetch, cancel, state: ext_t3k_* */

void t3k_poll(void);                                        /* from the main loop */
const char *t3k_fetched(void);                              /* the last file downloaded, or "" */
