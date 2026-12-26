/*
 * The first run: which pedal, its effects, the sound card. Each pedal keeps a store of its own in the program's data,
 * made from factory/<pedal>.bin beside the program. The step still to be done is kept in the configuration (setup):
 * "pedal" (first run), "switch" (another pedal, later), "audio"; no file = nothing to do.
 */
#pragma once

#include <stddef.h>

/* before the store is opened: a store that is not there, and was not asked for, starts the first run */
void setup_start(int missing);
void setup_poll(void);                          /* from the main loop */
void setup_stop(void);

const char *setup_step(void);                   /* "", "pedal", "switch" or "audio" */
void setup_set(const char *step);
/* "gp150" or "matribox": its store, and the program starts again if it is another one; else why not
   ("effects" = the GP-150's are to be got first) */
const char *setup_pedal(const char *name);
/* the store in use back to the factory's of its pedal: the program starts again; the old one is kept as .before-reset */
const char *setup_reset(void);
void setup_reset_apply(void);                   /* at the end of main: nothing writes the store any more */
/* the GP-150's effects into the effects' folder: downloaded, or from the .zip given ("" = none) */
const char *setup_effects(const char *zip);
const char *setup_effects_state(void);          /* the helper's last line (JSON), "" = none */
