/* See setup.h. */
#define _GNU_SOURCE
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include "child.h"
#include "os.h"
#include "platform/audio.h"
#include "setup.h"
#include "storage.h"

static char step[8];
static int fresh;                               /* the store in use was made empty by this run */
static struct child helper;
static char reset_from[STORAGE_PATH];            /* a factory store to be put over the one in use */
static char said[512];                          /* its last line, also after it has ended */

const char *setup_step(void) { return step; }

void setup_set(const char *to)
{
    const char *file = storage_config_file("setup");
    snprintf(step, sizeof step, "%s", to);
    if (!step[0]) {
        remove(file);
        return;
    }
    FILE *f = fopen(file, "w");
    if (f) {
        fprintf(f, "%s\n", step);
        fclose(f);
    }
}

void setup_start(int missing)
{
    FILE *f = fopen(storage_config_file("setup"), "r");
    if (f) {
        if (fgets(step, sizeof step, f))
            step[strcspn(step, "\r\n")] = 0;
        fclose(f);
    }
    fresh = missing;
    if (missing)
        setup_set("pedal");
}

/* 0 = copied: whole, or not at all */
static int copy(const char *from, const char *to)
{
    char part[STORAGE_PATH + 8], buf[1 << 16];
    snprintf(part, sizeof part, "%s.part", to);
    FILE *in = fopen(from, "rb"), *out = in ? fopen(part, "wb") : 0;
    int ok = out != 0;
    for (size_t n; ok && (n = fread(buf, 1, sizeof buf, in));)
        ok = fwrite(buf, 1, n, out) == n;
    ok = ok && !ferror(in);
    if (in)
        fclose(in);
    if (out)
        ok = !fclose(out) && ok;
    if (ok) {
        remove(to);                             /* Windows does not rename over a file */
        ok = !rename(part, to);
    }
    if (!ok)
        remove(part);
    return !ok;
}

static int has_effects(const char *folder)
{
    DIR *d = folder[0] ? opendir(folder) : 0;
    struct dirent *e;
    int found = 0;
    while (d && !found && (e = readdir(d))) {
        const char *dot = strrchr(e->d_name, '.');
        found = dot && !strcasecmp(dot, ".vfx");
    }
    if (d)
        closedir(d);
    return found;
}

const char *setup_pedal(const char *name)
{
    const int gp150 = !strcmp(name, "gp150");
    if (!gp150 && strcmp(name, "matribox"))
        return "command";
    struct desktop_storage s = *storage_now();
    if (gp150 && !has_effects(s.vfx))
        return "effects";
    char file[32], factory[STORAGE_PATH], target[STORAGE_PATH];
    snprintf(file, sizeof file, "%s.bin", name);
    snprintf(target, sizeof target, "%s", storage_data_file(file));
    const int current = !strcmp(target, s.store);
    const int missing = access(target, F_OK) != 0 || (current && fresh);
    if (missing) {
        snprintf(file, sizeof file, "factory/%s.bin", name);
        if (os_beside(factory, sizeof factory, file) || access(factory, R_OK))
            fprintf(stderr, "setup: no %s beside the program: the store starts empty\n", file);
        else if (copy(factory, target))
            return "read_only";
    }
    setup_set(!strcmp(step, "pedal") ? "audio" : "");
    if (current && !missing)
        return 0;
    snprintf(s.store, sizeof s.store, "%s", target);
    s.rate = gp150 ? 48000 : 44100;
    storage_restart(&s, 0);
    return 0;
}

const char *setup_reset(void)
{
    char name[32], factory[STORAGE_PATH];
    snprintf(name, sizeof name, "factory/%s.bin", AUDIO_RATE == 48000 ? "gp150" : "matribox");
    if (os_beside(factory, sizeof factory, name) || access(factory, R_OK))
        return "not_found";
    snprintf(reset_from, sizeof reset_from, "%s", factory);
    storage_restart(storage_now(), 0);
    return 0;
}

void setup_reset_apply(void)
{
    const char *store = storage_now()->store;
    char old[STORAGE_PATH + 16];
    if (!reset_from[0])
        return;
    snprintf(old, sizeof old, "%s.before-reset", store);
    if (copy(store, old) || copy(reset_from, store))
        fprintf(stderr, "setup: %s was not reset\n", store);
}

const char *setup_effects(const char *zip)
{
    const char *folder = storage_now()->vfx;
    if (!folder[0])
        return "not_found";
    child_stop(&helper);
    said[0] = 0;
    return child_start(&helper, "effects_helper.py", zip, folder);
}

const char *setup_effects_state(void) { return said; }

void setup_poll(void)
{
    if (!child_poll(&helper))
        return;
    /* it ends after its last word, which child.c then takes for "helper_ended" */
    const int over = !strncmp(said, "{\"state\":\"done\"", 15) || !strncmp(said, "{\"state\":\"error\"", 16);
    if (over && !child_running(&helper))
        return;
    snprintf(said, sizeof said, "%s", helper.state);
    if (!strncmp(said, "{\"state\":\"done\"", 15))
        storage_changed();
}

void setup_stop(void) { child_stop(&helper); }
