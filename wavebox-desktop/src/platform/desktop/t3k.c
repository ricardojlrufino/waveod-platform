/* See t3k.h. The network and TONE3000's sign-in are the helper's (child.h). */
#include <stdio.h>
#include <string.h>
#include "child.h"
#include "storage.h"
#include "t3k.h"

static struct child helper;

const char *ext_t3k_state(uint32_t *n)
{
    *n = helper.len;
    return helper.state ? helper.state : "";
}

void ext_t3k_cancel(void) { child_stop(&helper); }

const char *ext_t3k_begin(int ir)
{
    const char *folder = ir ? storage_now()->irs : storage_now()->nam;
    ext_t3k_cancel();
    if (!folder[0])
        return ir ? "no IRs folder is chosen (the Audio and files screen)" : "no NAM folder is chosen (the Audio and files screen)";
    return child_start(&helper, "t3k_helper.py", ir ? "ir" : "nam", folder);
}

const char *ext_t3k_fetch(uint32_t model)
{
    char cmd[32];
    snprintf(cmd, sizeof cmd, "fetch %u", (unsigned)model);
    return child_send(&helper, cmd) ? "no tone is open: choose it again" : 0;
}

void t3k_poll(void)
{
    if (child_poll(&helper) && !strncmp(helper.state, "{\"state\":\"fetched\"", 18))
        storage_changed();                      /* the folder has a file more */
}
