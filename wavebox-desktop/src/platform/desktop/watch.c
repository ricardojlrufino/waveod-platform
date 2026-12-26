/*
 * The sound cards coming and going. Looked at once a second (only the cards' names: cheap); after a change, the
 * devices in use are looked for, once the sound server has had time to take the card in too, and opened again when
 * one of them left or came back. A card pulled out and put back between two looks is told by the stream (audio.c).
 */
#include <alsa/asoundlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "desktop.h"

#define LOOK_MS     1000
#define SETTLE      2               /* looks after a change before the devices are opened: a card just put in is not ready */

#define NO_INPUT    "The input device is unplugged: waiting for it"
#define NO_OUTPUT   "The output device is unplugged: waiting for it"

static unsigned changes;            /* for the web editor: its lists are to be made again */

unsigned desktop_cards_changes(void) { return changes; }

static void cards_now(char *out, size_t size)
{
    size_t used = 0;
    out[0] = 0;
    for (int card = -1; !snd_card_next(&card) && card >= 0;) {
        char *name = 0;
        if (!snd_card_get_name(card, &name) && used < size)
            used += (size_t)snprintf(out + used, size - used, "%d:%s;", card, name);
        free(name);
    }
}

/* whether the chosen device is there: none and ALSA's own devices always are */
static int present(const char *id, int output)
{
    struct desktop_card list[DESKTOP_CARDS_MAX];
    if (!id[0] || !strncmp(id, "pcm:", 4))
        return 1;
    int n = desktop_cards(output, list, DESKTOP_CARDS_MAX);
    for (int i = 0; i < n; i++)
        if (!strcmp(list[i].id, id))
            return 1;
    return 0;
}

void desktop_watch(uint32_t now_ms)
{
    static char seen[512];
    static uint32_t at;
    static int started, settle, had_in, had_out;
    static char in_id[200], out_id[200];
    if (started && now_ms - at < LOOK_MS)
        return;
    at = now_ms;
    char now[sizeof seen];
    cards_now(now, sizeof now);
    struct desktop_audio o;
    desktop_audio_current(&o);
    const int chosen = strcmp(o.card, in_id) || strcmp(o.out_card, out_id);     /* another device was picked */
    const int changed = started && strcmp(now, seen);
    snprintf(seen, sizeof seen, "%s", now);
    if (!started || chosen) {
        snprintf(in_id, sizeof in_id, "%s", o.card);
        snprintf(out_id, sizeof out_id, "%s", o.out_card);
        had_in = present(o.card, 0);
        had_out = present(o.out_card, 1);
        if (!started && (!had_in || !had_out))              /* absent from the start: said as such, not as ALSA does */
            desktop_audio_reopen(!had_in ? NO_INPUT : NO_OUTPUT);
        started = 1;
    }
    if (changed) {
        changes++;
        settle = SETTLE;
        return;
    }
    const int gone = desktop_audio_gone();
    if (!gone && (!settle || --settle))
        return;
    changes++;                              /* the sound server's devices are there by now */
    const int in = present(o.card, 0), out = present(o.out_card, 1);
    if (gone || in != had_in || out != had_out) {
        fprintf(stderr, "audio: the input is %s, the output is %s\n", in ? "there" : "unplugged", out ? "there" : "unplugged");
        desktop_audio_reopen(!in ? NO_INPUT : !out ? NO_OUTPUT : 0);
    }
    had_in = in;
    had_out = out;
}
