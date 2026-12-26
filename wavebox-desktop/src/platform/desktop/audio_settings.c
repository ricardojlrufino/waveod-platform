/* The audio options, kept in a file. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "desktop.h"

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static float gain(const char *v) { float g = strtof(v, 0); return g >= 0.0f && g <= 16.0f ? g : 1.0f; }

void desktop_settings_set(struct desktop_audio *o, const char *key, const char *value)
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

void desktop_settings_pair(struct desktop_audio *o, const struct desktop_audio *was)
{
    const int out = !strcmp(o->card, was->card);        /* which side was chosen: the output, or the input */
    const char *chosen = out ? o->out_card : o->card;
    char *other = out ? o->card : o->out_card;
    const int asio = !strncmp(chosen, "asio:", 5);
    if (chosen[0] && strcmp(chosen, other) && (asio || !strncmp(other, "asio:", 5)))
        snprintf(other, sizeof o->card, "%s", asio ? chosen : "pcm:default");
}

void desktop_settings_load(const char *file, struct desktop_audio *o)
{
    FILE *f = fopen(file, "r");
    char line[256];
    int has_out = 0;
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (eq) {
            *eq = 0;
            desktop_settings_set(o, line, eq + 1);
            has_out |= !strcmp(line, "out_card");
        }
    }
    if (f) {
        fclose(f);
        if (!has_out)                           /* a file from when one card did both */
            desktop_settings_split(o);
    }
}

void desktop_settings_save(const char *file, const struct desktop_audio *o)
{
    FILE *f = fopen(file, "w");
    if (!f) {
        perror(file);
        return;
    }
    fprintf(f, "card=%s\nin=%d\nout_card=%s\nout=%d\nout_mono=%d\nperiods=%d\nin_gain=%g\nout_gain=%g\n",
            o->card, o->in + 1, o->out_card, o->out + 1, o->out_mono, o->periods, (double)o->in_gain, (double)o->out_gain);
    fclose(f);
}
