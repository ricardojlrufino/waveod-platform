/*
 * The web editor's Audio and files screen: the sound card and its options, the levels, the store and the folders, and a
 * look into this computer's folders to choose them (the page cannot see paths). A command comes over the WebSocket
 * (editor/wv_msgs.c), runs at once in the main loop, and answers with a line of JSON or a word that says why not:
 *
 *   state                          everything the screen shows; the levels are since the last one asked
 *   cards                          the devices, looked for again
 *   audio KEY=VALUE<TAB>...        options as they are kept (audio_settings.c); applied and kept
 *   run 0|1                        the devices closed, or open again
 *   list EXT PATH                  the folders and the EXT files ("-" = none) in a folder, or around a file; "" = home
 *   folder vfx|irs|nam PATH        another folder ("" = none)
 *   store PATH, new RATE PATH      another store, or one to be made: the program starts again
 *   import PATH                    a GP-150 preset into the store (48 kHz)
 *   factory PATH                   the Matribox's factory presets into the store (44.1 kHz): starts again
 *   vfx                            the imported effects: block id, knobs and what the file says (its JSON, in a text)
 *   panel                          the settings window of the ASIO driver that is open
 *   quit                           the program ends
 *   setup                          the first run (setup.h): the step, the rate and the effects' helper
 *   setup pedal|switch|audio|done  another step
 *   pedal gp150|matribox           that pedal's store: may start the program again
 *   effects PATH                   the GP-150's effects: downloaded, or from a .zip
 *   reset                          the factory store of this pedal over the one in use: starts again
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "desktop.h"
#include "fw/library.h"
#include "media.h"
#include "os.h"
#include "platform/audio.h"
#include "sdk/wvfx.h"
#include "setup.h"
#include "storage.h"

#define ANSWER_MAX  (1u << 20)
#define VFX_MAX     8192u               /* room for one effect of `vfx` */
#define NAMES_MAX   4096

static char answer[ANSWER_MAX];
static uint32_t len;
static const char *settings;                    /* the file the audio options are kept in */
static int quit;

void desktop_host_start(const char *file) { settings = file; }
int desktop_host_quit(void) { return quit; }

__attribute__((format(printf, 1, 2))) static void put(const char *form, ...)
{
    va_list v;
    va_start(v, form);
    int n = vsnprintf(answer + len, sizeof answer - len, form, v);
    va_end(v);
    len = n < 0 ? len : len + (uint32_t)n < sizeof answer ? len + (uint32_t)n : (uint32_t)sizeof answer - 1;
}

/* a JSON string; bytes that are not UTF-8 pass as they are, and the page shows them as unknown */
static void put_text(const char *s)
{
    put("\"");
    for (; *s; s++)
        if (*s == '"' || *s == '\\')
            put("\\%c", *s);
        else if ((unsigned char)*s < 0x20)
            put("\\u%04x", *s);
        else
            put("%c", *s);
    put("\"");
}

static void put_member(const char *key, const char *value)
{
    put(",\"%s\":", key);
    put_text(value);
}

static void put_path(const char *key, const char *path)
{
    char text[STORAGE_PATH + 1];
    snprintf(text, sizeof text, "%s%s", path[0] ? os_page_root() : "", path);
    put_member(key, text);
}

static void state(void)
{
    struct desktop_audio o;
    const struct desktop_storage *s = storage_now();
    float in, out, worst, peaks[DESKTOP_CHANNELS_MAX];
    int ins, outs;
    desktop_audio_current(&o);
    desktop_audio_levels(&in, &out, &worst);
    desktop_audio_channels(&ins, &outs);
    put("{\"rate\":%d,\"frames\":%d,\"in\":%d,\"out\":%d,\"out_mono\":%d,\"periods\":%d,\"in_gain\":%g,\"out_gain\":%g",
        AUDIO_RATE, AUDIO_FRAMES, o.in + 1, o.out + 1, o.out_mono, o.periods, (double)o.in_gain, (double)o.out_gain);
    put(",\"inputs\":%d,\"outputs\":%d,\"playing\":%d,\"late\":%u,\"worst_us\":%.0f,\"in_peak\":%.5f,\"out_peak\":%.5f,\"peaks\":[",
        ins, outs, desktop_audio_playing(), (unsigned)audio_late_blocks(), (double)worst, (double)in, (double)out);
    const int channels = desktop_audio_channel_peaks(0, peaks);
    for (int c = 0; c < channels; c++)
        put("%s%.5f", c ? "," : "", (double)peaks[c]);
    put("],\"cards\":%u", desktop_cards_changes());
    put_member("card", o.card);
    put_member("out_card", o.out_card);
    put_member("error", desktop_audio_error());
    put_path("store", s->store);
    put_path("vfx", s->vfx);
    put_path("irs", s->irs);
    put_path("nam", s->nam);
    put(",\"found\":[%d,%d,%d,%d],\"skipped\":%d}", ext_vfx_count(), ext_media_count(MENU_CAB), ext_media_count(MENU_IR),
        ext_media_count(MENU_CLONE), media_skipped(MEDIA_CAB) + media_skipped(MEDIA_IR) + media_skipped(MEDIA_NAM));
}

static void effects(void)
{
    int n = 0;
    put("[");
    for (int i = 0; i < ext_vfx_count() && len < sizeof answer - VFX_MAX; i++) {
        const struct wvfx_desc *d = ext_vfx_block(i);
        const char *about = desktop_vfx_about(i);
        if (!ext_vfx_imported(d->id))
            continue;
        put("%s{\"id\":%u,\"knobs\":[", n++ ? "," : "", (unsigned)d->id);
        for (int k = 0; k < d->nparams; k++) {
            put(k ? "," : "");
            put_text(d->params[k].name);
        }
        put("]");
        if (about)
            put_member("about", about);
        put("}");
    }
    put("]");
}

static void setup(void)
{
    const char *helper = setup_effects_state();
    put("{\"step\":\"%s\",\"rate\":%d,\"effects\":%s}", setup_step(), AUDIO_RATE, helper[0] ? helper : "null");
}

static void cards(void)
{
    struct desktop_card list[DESKTOP_CARDS_MAX];
    for (int output = 0; output < 2; output++) {
        const int n = desktop_cards(output, list, DESKTOP_CARDS_MAX);
        put(output ? "],\"outputs\":[" : "{\"inputs\":[");
        for (int i = 0; i < n; i++) {
            put("%s{\"name\":", i ? "," : "");
            put_text(list[i].name);
            put_member("id", list[i].id);
            put("}");
        }
    }
    put("]}");
}

static const char *audio(char *options)
{
    struct desktop_audio o, was;
    char *rest = 0;
    desktop_audio_current(&o);
    was = o;
    for (char *p = strtok_r(options, "\t", &rest); p; p = strtok_r(0, "\t", &rest)) {
        char *eq = strchr(p, '=');
        if (!eq)
            return "command";
        *eq = 0;
        desktop_settings_set(&o, p, eq + 1);
    }
    if (strcmp(o.card, was.card) || strcmp(o.out_card, was.out_card))
        desktop_settings_pair(&o, &was);
    desktop_audio_apply(&o);
    if (settings)
        desktop_settings_save(settings, &o);
    state();
    return 0;
}

static int is_folder(const char *path)
{
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}

static int by_name(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

static void put_names(char **names, int n)
{
    qsort(names, (size_t)n, sizeof *names, by_name);
    for (int i = 0; i < n; i++) {
        put(i ? "," : "");
        put_text(names[i]);
        free(names[i]);
    }
}

static const char *list(const char *ext, const char *asked)
{
    static char *folders[NAMES_MAX], *files[NAMES_MAX];
    char path[STORAGE_PATH], full[STORAGE_PATH + 260];
    int nfolders = 0, nfiles = 0, more = 0;
    char drives[26][4];
    if (asked[0])
        snprintf(path, sizeof path, "%s", asked);
    else
        os_home(path, sizeof path);
    if (!os_absolute(path) && strcmp(path, "/"))
        return "path";
    DIR *d = 0;
    int ndrives = 0;
    while (!(path[1] ? 0 : (ndrives = os_drives(drives, 26))) && !(d = is_folder(path) ? opendir(path) : 0)) {
        char *slash = strrchr(path, '/');       /* a file, or gone: the folder it is in */
        if (!slash || !path[1])
            return "not_found";
        const int drive = path[0] != '/' && slash == path + 2;  /* C:/ */
        if (drive && !slash[1])                 /* that is not there: the drives */
            strcpy(path, "/");
        else
            slash[slash == path || drive] = 0;
    }
    for (int i = 0; i < ndrives; i++)
        folders[nfolders++] = strdup(drives[i]);
    for (struct dirent *e; d && (e = readdir(d));) {
        const char *dot = strrchr(e->d_name, '.');
        if (e->d_name[0] == '.')
            continue;
        snprintf(full, sizeof full, "%s/%s", path, e->d_name);
        const int folder = is_folder(full);
        if (!folder && (!dot || strcasecmp(dot, ext)))
            continue;
        if (folder ? nfolders < NAMES_MAX : nfiles < NAMES_MAX)
            *(folder ? &folders[nfolders++] : &files[nfiles++]) = strdup(e->d_name);
        else
            more = 1;
    }
    if (d)
        closedir(d);
    if (path[1] && path[strlen(path) - 1] == '/')        /* C:/ */
        path[strlen(path) - 1] = 0;
    put("{\"more\":%d", more);
    if (path[1])
        put_path("path", path);
    else
        put_member("path", path);
    put(",\"folders\":[");
    put_names(folders, nfolders);
    put("],\"files\":[");
    put_names(files, nfiles);
    put("]}");
    return len < sizeof answer - 1 ? 0 : "too_many";
}

static const char *folder(const char *which, const char *path)
{
    struct desktop_storage s = *storage_now();
    char *to = !strcmp(which, "vfx") ? s.vfx : !strcmp(which, "irs") ? s.irs : !strcmp(which, "nam") ? s.nam : 0;
    if (!to)
        return "command";
    if (path[0] && (!os_absolute(path) || !is_folder(path)))
        return "not_found";
    snprintf(to, STORAGE_PATH, "%s", path);
    storage_folders(&s);
    return 0;
}

/* another store, or one at a path where there is nothing yet (rate != 0) */
static const char *store(const char *path, int rate)
{
    struct desktop_storage s = *storage_now();
    char parent[STORAGE_PATH];
    if (!os_absolute(path))
        return "path";
    snprintf(parent, sizeof parent, "%s", path);
    *strrchr(parent, '/') = 0;
    if (!rate && (access(path, R_OK | W_OK) || is_folder(path)))
        return "not_found";
    if (rate && !access(path, F_OK))
        return "exists";
    if (rate && access(parent[0] ? parent : "/", W_OK))
        return "read_only";
    if (!strcmp(path, s.store))
        return 0;
    snprintf(s.store, sizeof s.store, "%s", path);
    if (rate)
        s.rate = rate;
    storage_restart(&s, 0);
    return 0;
}

const char *ext_host_command(char *command, const char **out, uint32_t *size)
{
    const char *why = 0;
    char *rest = strchr(command, ' '), *word = command;
    len = 0;
    answer[0] = 0;
    if (rest)
        *rest++ = 0;
    else
        rest = command + strlen(command);
    char *second = strchr(rest, ' ');           /* what follows the first word of `rest`: a path may have spaces */
    char *path = second ? second + 1 : rest + strlen(rest);
    if (strlen(rest) >= STORAGE_PATH || strpbrk(rest, "\r\n")) {    /* the paths are kept in lines */
        why = "path";
    } else if (!strcmp(word, "state")) {
        state();
    } else if (!strcmp(word, "setup")) {
        if (rest[0])
            setup_set(strcmp(rest, "done") ? rest : "");
        setup();
    } else if (!strcmp(word, "pedal")) {
        why = setup_pedal(rest);
    } else if (!strcmp(word, "reset")) {
        why = setup_reset();
    } else if (!strcmp(word, "effects")) {
        os_from_page(rest);
        why = setup_effects(rest);
    } else if (!strcmp(word, "cards")) {
        cards();
    } else if (!strcmp(word, "audio")) {
        why = audio(rest);
    } else if (!strcmp(word, "run")) {
        desktop_audio_stop(rest[0] == '0');
        state();
    } else if (!strcmp(word, "vfx")) {
        effects();
    } else if (!strcmp(word, "panel")) {
        desktop_audio_panel();
    } else if (!strcmp(word, "quit")) {
        quit = 1;
    } else if (!strcmp(word, "store")) {
        os_from_page(rest);
        why = store(rest, 0);
    } else if (!strcmp(word, "import")) {
        os_from_page(rest);
        why = AUDIO_RATE != 48000 ? "rate" : storage_import(rest) ? "failed" : 0;
    } else if (!strcmp(word, "factory")) {
        os_from_page(rest);
        why = AUDIO_RATE != 44100 ? "rate" : access(rest, R_OK) || is_folder(rest) ? "not_found" : 0;
        if (!why)
            storage_restart(storage_now(), rest);
    } else {
        if (second)
            *second = 0;
        os_from_page(path);
        why = !strcmp(word, "list") ? list(rest, path) : !strcmp(word, "folder") ? folder(rest, path)
            : !strcmp(word, "new") && (atoi(rest) == 48000 || atoi(rest) == 44100) ? store(path, atoi(rest)) : "command";
    }
    *out = answer;
    *size = len;
    return why;
}
