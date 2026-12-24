/* The sound cards there are to choose from, direct (ALSA) or through the sound server (PipeWire, PulseAudio), and the audio options kept in a file beside the store. */
#include <alsa/asoundlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "desktop.h"

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static float gain(const char *v) { float g = strtof(v, 0); return g >= 0.0f && g <= 16.0f ? g : 1.0f; }

static void set(struct desktop_audio *o, const char *key, const char *value)
{
    if (!strcmp(key, "card"))
        snprintf(o->card, sizeof o->card, "%s", value);
    else if (!strcmp(key, "in"))
        o->in = clamp(atoi(value), 1, 2) - 1;
    else if (!strcmp(key, "periods"))
        o->periods = clamp(atoi(value), DESKTOP_PERIODS_MIN, DESKTOP_PERIODS_MAX);
    else if (!strcmp(key, "in_gain"))
        o->in_gain = gain(value);
    else if (!strcmp(key, "out_gain"))
        o->out_gain = gain(value);
}

void desktop_settings_load(const char *file, struct desktop_audio *o, char editor[DESKTOP_URL])
{
    FILE *f = fopen(file, "r");
    char line[DESKTOP_URL + 32];
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (eq) {
            *eq = 0;
            if (!strcmp(line, "editor"))
                snprintf(editor, DESKTOP_URL, "%.*s", DESKTOP_URL - 1, eq + 1);
            else
                set(o, line, eq + 1);
        }
    }
    if (f)
        fclose(f);
}

void desktop_settings_save(const char *file, const struct desktop_audio *o, const char *editor)
{
    FILE *f = fopen(file, "w");
    if (!f) {
        perror(file);
        return;
    }
    fprintf(f, "card=%s\nin=%d\nperiods=%d\nin_gain=%g\nout_gain=%g\neditor=%s\n", o->card, o->in + 1, o->periods,
            (double)o->in_gain, (double)o->out_gain, editor);
    fclose(f);
}

/* the sound server's devices of one direction, from pactl: their names and descriptions */
struct device { char name[96], about[96]; };

static int devices(const char *what, struct device *d, int max)
{
    char command[64], line[512], name[96] = "";
    int n = 0;
    snprintf(command, sizeof command, "LC_ALL=C pactl list %s 2>/dev/null", what);
    FILE *p = popen(command, "r");
    while (p && fgets(line, sizeof line, p)) {
        line[strcspn(line, "\n")] = 0;
        if (!strncmp(line, "\tName: ", 7)) {
            snprintf(name, sizeof name, "%.95s", line + 7);
        } else if (!strncmp(line, "\tDescription: ", 14) && name[0] && n < max && !strstr(name, ".monitor")) {
            snprintf(d[n].name, sizeof d[n].name, "%s", name);
            snprintf(d[n++].about, sizeof d->about, "%.95s", line + 14);
        }
    }
    if (p)
        pclose(p);
    return n;
}

/* "usb-X.analog-stereo" of "alsa_output.usb-X.analog-stereo": the part before the profile is the card's */
static int card_of(const char *name, const char *prefix, char *out, size_t size)
{
    size_t n = strlen(prefix);
    const char *dot = strrchr(name, '.');
    if (strncmp(name, prefix, n) || !dot || dot < name + n)
        return 0;
    snprintf(out, size, "%.*s", (int)(dot - name - (long)n), name + n);
    return 1;
}

/* the server's cards that have both an output and an input */
static int server_cards(struct desktop_card *list, int max)
{
    struct device out[DESKTOP_CARDS_MAX], in[DESKTOP_CARDS_MAX];
    int nout = devices("sinks", out, DESKTOP_CARDS_MAX), nin = devices("sources", in, DESKTOP_CARDS_MAX), n = 0;
    for (int i = 0; i < nout; i++) {
        char a[96], b[96];
        if (!card_of(out[i].name, "alsa_output.", a, sizeof a))
            continue;
        for (int k = 0; k < nin && n < max; k++)
            if (card_of(in[k].name, "alsa_input.", b, sizeof b) && !strcmp(a, b)) {
                snprintf(list[n].id, sizeof list->id, "pulse:%.95s,%.95s", out[i].name, in[k].name);
                snprintf(list[n++].name, sizeof list->name, "%.80s (shared, sound server)", out[i].about);
                break;
            }
    }
    return n;
}

int desktop_cards(struct desktop_card *list, int max)
{
    int n = 0, index = -1;
    list[n].id[0] = 0;
    snprintf(list[n++].name, sizeof list->name, "No sound card");
    snprintf(list[n].id, sizeof list[n].id, "pcm:default");
    snprintf(list[n++].name, sizeof list->name, "System default (sound server)");
    while (n < max && !snd_card_next(&index) && index >= 0) {
        char ctl[16];
        snd_ctl_t *h;
        snd_ctl_card_info_t *info;
        snd_ctl_card_info_alloca(&info);
        snprintf(ctl, sizeof ctl, "hw:%d", index);
        if (snd_ctl_open(&h, ctl, 0))
            continue;
        if (!snd_ctl_card_info(h, info)) {
            snprintf(list[n].id, sizeof list[n].id, "%s", snd_ctl_card_info_get_id(info));
            snprintf(list[n++].name, sizeof list->name, "%s (direct)", snd_ctl_card_info_get_name(info));
        }
        snd_ctl_close(h);
    }
    return n + server_cards(list + n, max - n);
}
