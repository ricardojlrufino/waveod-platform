/* See market.h. */
#include <stdio.h>
#include <string.h>
#include "child.h"
#include "market.h"
#include "platform/audio.h"
#include "storage.h"

static struct child helper;

const char *ext_market_state(uint32_t *n)
{
    *n = helper.len;
    return helper.state ? helper.state : "";
}

void market_stop(void) { child_stop(&helper); }

void market_poll(void)
{
    if (child_poll(&helper) && strstr(helper.state, "\"installed_now\":"))
        storage_changed();                      /* the effects' folder has a file more */
}

const char *ext_market_command(const char *command, uint32_t seq)
{
    static char line[STORAGE_PATH + 64];
    if (strcmp(command, "open"))
        return "not a command";
    if (ext_rate != 48000)
        return "VFX effects need a 48 kHz store";
    if (!storage_now()->vfx[0])
        return "no effects folder is chosen (the Audio and files screen)";
    snprintf(line, sizeof line, "open %u %s", (unsigned)seq, storage_now()->vfx);
    if (!child_running(&helper)) {
        const char *why = child_start(&helper, "market_helper.py", storage_config_file("market_site"), "");
        if (why)
            return why;
    }
    return child_send(&helper, line) ? "the marketplace's helper is gone" : 0;
}
