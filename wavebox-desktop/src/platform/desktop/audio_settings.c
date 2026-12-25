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
    else if (!strcmp(key, "out_card"))
        snprintf(o->out_card, sizeof o->out_card, "%s", value);
    else if (!strcmp(key, "in"))
        o->in = clamp(atoi(value), 1, DESKTOP_CHANNELS_MAX) - 1;
    else if (!strcmp(key, "out"))
        o->out = clamp(atoi(value), 1, DESKTOP_CHANNELS_MAX) - 1;
    else if (!strcmp(key, "out_mono"))
        o->out_mono = atoi(value) != 0;
    else if (!strcmp(key, "periods"))
        o->periods = clamp(atoi(value), DESKTOP_PERIODS_MIN, DESKTOP_PERIODS_MAX);
    else if (!strcmp(key, "in_gain"))
        o->in_gain = gain(value);
    else if (!strcmp(key, "out_gain"))
        o->out_gain = gain(value);
}

void desktop_settings_split(struct desktop_audio *o)
{
    char *comma = !strncmp(o->card, "pulse:", 6) ? strchr(o->card, ',') : 0;    /* "pulse:OUTPUT,INPUT" */
    if (comma) {
        snprintf(o->out_card, sizeof o->out_card, "%.*s", (int)(comma - o->card), o->card);
        memmove(o->card + 6, comma + 1, strlen(comma + 1) + 1);
    } else {
        snprintf(o->out_card, sizeof o->out_card, "%s", o->card);
    }
}

void desktop_settings_load(const char *file, struct desktop_audio *o, char editor[DESKTOP_URL])
{
    FILE *f = fopen(file, "r");
    char line[DESKTOP_URL + 32];
    int has_out = 0;
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (eq) {
            *eq = 0;
            if (!strcmp(line, "editor"))
                snprintf(editor, DESKTOP_URL, "%.*s", DESKTOP_URL - 1, eq + 1);
            else
                set(o, line, eq + 1);
            has_out |= !strcmp(line, "out_card");
        }
    }
    if (f) {
        fclose(f);
        if (!has_out)                           /* a file from when one card did both */
            desktop_settings_split(o);
    }
}

void desktop_settings_save(const char *file, const struct desktop_audio *o, const char *editor)
{
    FILE *f = fopen(file, "w");
    if (!f) {
        perror(file);
        return;
    }
    fprintf(f, "card=%s\nin=%d\nout_card=%s\nout=%d\nout_mono=%d\nperiods=%d\nin_gain=%g\nout_gain=%g\neditor=%s\n",
            o->card, o->in + 1, o->out_card, o->out + 1, o->out_mono, o->periods, (double)o->in_gain, (double)o->out_gain,
            editor);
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

int desktop_cards(int output, struct desktop_card *list, int max)
{
    const snd_pcm_stream_t dir = output ? SND_PCM_STREAM_PLAYBACK : SND_PCM_STREAM_CAPTURE;
    int n = 0, index = -1;
    list[n].id[0] = 0;
    snprintf(list[n++].name, sizeof list->name, "None");
    snprintf(list[n].id, sizeof list[n].id, "pcm:default");
    snprintf(list[n++].name, sizeof list->name, "System default (sound server)");
    while (n < max && !snd_card_next(&index) && index >= 0) {
        char ctl[16];
        snd_ctl_t *h;
        snd_ctl_card_info_t *info;
        snd_pcm_info_t *pcm;
        snd_ctl_card_info_alloca(&info);
        snd_pcm_info_alloca(&pcm);
        snprintf(ctl, sizeof ctl, "hw:%d", index);
        if (snd_ctl_open(&h, ctl, 0))
            continue;
        int device = -1, has = 0;               /* plughw:CARD is its device 0: the card must record (play) there */
        snd_pcm_info_set_device(pcm, 0);
        snd_pcm_info_set_stream(pcm, dir);
        has = !snd_ctl_pcm_next_device(h, &device) && device == 0 && !snd_ctl_pcm_info(h, pcm);
        if (has && !snd_ctl_card_info(h, info)) {
            snprintf(list[n].id, sizeof list[n].id, "%s", snd_ctl_card_info_get_id(info));
            snprintf(list[n++].name, sizeof list->name, "%s (direct)", snd_ctl_card_info_get_name(info));
        }
        snd_ctl_close(h);
    }
    struct device server[DESKTOP_CARDS_MAX];
    int count = devices(output ? "sinks" : "sources", server, DESKTOP_CARDS_MAX);
    for (int i = 0; i < count && n < max; i++, n++) {
        snprintf(list[n].id, sizeof list->id, "pulse:%.95s", server[i].name);
        snprintf(list[n].name, sizeof list->name, "%.80s (shared, sound server)", server[i].about);
    }
    return n;
}
