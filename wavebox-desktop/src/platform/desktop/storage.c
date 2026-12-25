/* See storage.h. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "desktop.h"
#include "engine/audio_engine.h"
#include "fw/library.h"
#include "fw/presets.h"
#include "media.h"
#include "model/rig.h"
#include "storage.h"

#define LOOK_MS 2000

static struct desktop_storage now, restart;
static char factory_file[STORAGE_PATH];
static struct rig *rig;
static int chosen, wanted, imported;
static uint32_t loaded;                         /* the signature of what is loaded */

static const char *base(const char *env, const char *under, const char *name)
{
    static char path[STORAGE_PATH];
    const char *x = getenv(env), *home = getenv("HOME");
    if (x && x[0] == '/')
        snprintf(path, sizeof path, "%s/waveod-desktop", x);
    else
        snprintf(path, sizeof path, "%s/%s/waveod-desktop", home ? home : ".", under);
    for (char *p = path + 1; (p = strchr(p, '/')); p++) {
        *p = 0;
        mkdir(path, 0755);
        *p = '/';
    }
    mkdir(path, 0755);
    size_t n = strlen(path);
    snprintf(path + n, sizeof path - n, "/%s", name);
    return path;
}

const char *storage_config_file(const char *name) { return base("XDG_CONFIG_HOME", ".config", name); }

const char *storage_default_store(void)
{
    static char path[STORAGE_PATH];
    if (!path[0])
        snprintf(path, sizeof path, "%s", base("XDG_DATA_HOME", ".local/share", "waveod.bin"));
    return path;
}

/* the folder `name` of the program's data, made so that there is somewhere to put the files */
static void default_folder(char *out, const char *name)
{
    snprintf(out, STORAGE_PATH, "%s", base("XDG_DATA_HOME", ".local/share", name));
    mkdir(out, 0755);
}

void storage_load(struct desktop_storage *s)
{
    memset(s, 0, sizeof *s);
    s->rate = 48000;
    snprintf(s->store, sizeof s->store, "%s", storage_default_store());
    default_folder(s->vfx, "vfx");              /* the cabinets: CAB inside it (cabs_dir) */
    default_folder(s->irs, "irs");
    default_folder(s->nam, "nam");
    FILE *f = fopen(storage_config_file("storage"), "r");
    char line[STORAGE_PATH + 16];
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *v = strchr(line, '=');
        if (!v)
            continue;
        *v++ = 0;
        char *to = !strcmp(line, "store") && v[0] ? s->store : !strcmp(line, "vfx") ? s->vfx
                 : !strcmp(line, "irs") ? s->irs : !strcmp(line, "nam") ? s->nam : 0;
        if (to)
            snprintf(to, STORAGE_PATH, "%.*s", STORAGE_PATH - 1, v);
        else if (!strcmp(line, "rate") && (atoi(v) == 44100 || atoi(v) == 48000))
            s->rate = atoi(v);
    }
    if (f)
        fclose(f);
}

void storage_save(const struct desktop_storage *s)
{
    const char *file = storage_config_file("storage");
    FILE *f = fopen(file, "w");
    if (!f) {
        perror(file);
        return;
    }
    fprintf(f, "store=%s\nrate=%d\nvfx=%s\nirs=%s\nnam=%s\n", s->store, s->rate, s->vfx, s->irs, s->nam);
    fclose(f);
}

/* the cabinets' folder: CAB (or cab, Cabs...) inside the effects' one, else "" */
static const char *cabs_dir(void)
{
    static char inside[STORAGE_PATH + 260];
    DIR *d = now.vfx[0] ? opendir(now.vfx) : 0;
    struct dirent *e;
    inside[0] = 0;
    while (d && !inside[0] && (e = readdir(d)))
        if (!strcasecmp(e->d_name, "cab") || !strcasecmp(e->d_name, "cabs"))
            snprintf(inside, sizeof inside, "%s/%s", now.vfx, e->d_name);
    if (d)
        closedir(d);
    return inside;
}

static uint32_t signature(void)
{
    uint32_t h = media_signature(0, ext_rate == 48000 ? now.vfx : "", ".vfx");
    h = media_signature(h, cabs_dir(), ".wav");
    h = media_signature(h, cabs_dir(), ".tsv");
    h = media_signature(h, now.irs, ".wav");
    return media_signature(h, now.nam, ".nam");
}

static void read_folders(void)
{
    desktop_vfx_clear();
    if (ext_rate == 48000 && now.vfx[0])        /* the .vfx effects are built for 48 kHz */
        desktop_vfx_scan(now.vfx);
    media_scan(cabs_dir(), now.irs, now.nam);
    printf("folders: %d effects, %d cabinets, %d IRs, %d captures\n", ext_vfx_count(), ext_media_count(MENU_CAB),
           ext_media_count(MENU_IR), ext_media_count(MENU_CLONE));
}

void storage_start(const struct desktop_storage *s)
{
    now = *s;
    loaded = signature();
    read_folders();
}

void storage_attach(struct rig *r) { rig = r; }

const struct desktop_storage *storage_now(void) { return &now; }

void storage_folders(const struct desktop_storage *s)
{
    now = *s;
    storage_save(&now);
    chosen = 1;
}

void storage_poll(uint32_t now_ms)
{
    static uint32_t at, seen;
    if (imported) {                             /* presets written over: the one in play read again */
        imported = 0;
        rig_load(rig, rig->index);
    }
    if (!chosen && now_ms - at < LOOK_MS)
        return;
    at = now_ms;
    uint32_t h = signature();
    const int settled = h == seen;              /* a file still being copied changes from look to look */
    seen = h;
    if (!chosen && (h == loaded || !settled))
        return;
    chosen = 0;
    loaded = h;
    engine_suspend();                           /* what plays is about to be freed */
    read_folders();
    rig_library_changed(rig);                   /* the preset's effects found again by their ids, the chain rebuilt */
}

void storage_changed(void) { chosen = 1; }

void storage_status(char *out, unsigned size)
{
    int n = snprintf(out, size, "Found: %d effects, %d cabinets, %d user IRs, %d NAM captures.", ext_vfx_count(),
                     ext_media_count(MENU_CAB), ext_media_count(MENU_IR), ext_media_count(MENU_CLONE));
    int bad = media_skipped(MEDIA_CAB) + media_skipped(MEDIA_IR) + media_skipped(MEDIA_NAM);
    if (bad && n > 0 && (unsigned)n < size)
        snprintf(out + n, size - (unsigned)n, " %d files could not be used (see the program's output).", bad);
}

int storage_import(const char *path)
{
    const char *name = strrchr(path, '/');
    int at = atoi(name ? name + 1 : path) - 1;
    if (at < 0 || at >= PRESET_COUNT) {         /* no number in the name: the first one with nothing of the user's */
        for (at = 0; at < PRESET_COUNT - 1 && presets_map_value(&rig->src, at) != 0xffff; at++)
            ;
    }
    if (desktop_gp150_import(rig, path, at))
        return -1;
    imported = 1;
    return 0;
}

const char *ext_vfx_part(uint32_t total, uint32_t offset, const uint8_t *data, uint32_t n)
{
    static char *text;
    static uint32_t want, have;
    if (!offset) {
        free(text);
        text = 0;
        want = have = 0;
        if (ext_rate != 48000)
            return "VFX effects need a 48 kHz store";
        if (!now.vfx[0])
            return "no effects folder is chosen (the window's Storage page)";
        if (!total || total > 32u << 20 || !(text = malloc((size_t)total + 1)))
            return "the file is too large";
        want = total;
    }
    if (!text || total != want || offset != have || n > want - have)
        return "the parts came out of order";
    memcpy(text + have, data, n);
    have += n;
    if (have < want)
        return 0;
    text[want] = 0;
    uint32_t id = 0;
    const char *why = desktop_vfx_try(text, want, &id);
    if (!why) {                                 /* named by the effect's id: the same one again takes its place */
        char path[STORAGE_PATH + 40], part[STORAGE_PATH + 48];
        snprintf(path, sizeof path, "%s/imported", now.vfx);
        mkdir(path, 0755);
        snprintf(path, sizeof path, "%s/imported/%08x.vfx", now.vfx, (unsigned)id);
        snprintf(part, sizeof part, "%s.part", path);
        FILE *f = fopen(part, "wb");
        int ok = f && fwrite(text, 1, want, f) == want;
        if (f)
            ok = !fclose(f) && ok;
        if (ok && !rename(part, path))
            chosen = 1;
        else
            why = "it could not be written into the effects' folder";
    }
    free(text);
    text = 0;
    return why;
}

void storage_restart(const struct desktop_storage *s, const char *factory)
{
    restart = *s;
    snprintf(factory_file, sizeof factory_file, "%s", factory ? factory : "");
    storage_save(&restart);
    wanted = 1;
}

int storage_restart_wanted(void) { return wanted; }

/* the program over again, with the same options but for those of the files (kept in the configuration by now) */
void storage_exec(int argc, char **argv)
{
    static const char *const drop[] = { "--store", "--rate", "--vfx", "--irs", "--nam", "--factory", "--import" };
    char **args = calloc((size_t)argc + 3, sizeof *args);
    int n = 0;
    args[n++] = argv[0];
    for (int i = 1; args && i < argc; i++) {
        int skip = 0;
        for (unsigned k = 0; k < sizeof drop / sizeof drop[0]; k++) {
            size_t len = strlen(drop[k]);
            if (!strncmp(argv[i], drop[k], len) && (!argv[i][len] || argv[i][len] == '='))
                skip = argv[i][len] ? 1 : 2;    /* "--x=v", or "--x v" */
        }
        if (skip)
            i += skip - 1;
        else
            args[n++] = argv[i];
    }
    if (factory_file[0]) {
        args[n++] = "--factory";
        args[n++] = factory_file;
    }
    fflush(0);
    for (int fd = 3; fd < 1024; fd++)           /* the ports and the card are the new one's */
        close(fd);
    if (args)
        execv("/proc/self/exe", args);
    perror("restart");
}
