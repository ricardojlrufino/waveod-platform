/*
 * The GP-150's USB MIDI port as a virtual one of this computer, under its names, for the programs that control that
 * pedal: what arrives goes to midi/midi.c (program and control changes, the editor's SysEx) and the editor's answers and
 * notifications go out. Linux only (ALSA's sequencer): Windows has no way for a program to make a MIDI port.
 */
#include "desktop.h"

#ifdef _WIN32

int desktop_midi_port_open(void) { return -1; }
int desktop_midi_port_ready(void) { return 0; }
int desktop_midi_port_read(uint8_t *buf, int max) { return 0; }
void desktop_midi_port_write(const uint8_t *msg, int len) {}

#else

#include <alsa/asoundlib.h>
#include <stdio.h>
#include <string.h>

#define CLIENT  "GP-150"
#define PORT    "GP-150 MIDI 1"
#define MESSAGE 1024            /* above the editor's largest packet (editor/link.c: 512) */

static snd_seq_t *seq;
static snd_midi_event_t *encoder, *decoder;
static int port = -1;
static struct {                 /* the message being put together, then handed over: never in part among another's */
    uint8_t data[MESSAGE];
    int len, read, whole;
} in;

int desktop_midi_port_open(void)
{
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) < 0) {
        seq = 0;
        return -1;
    }
    snd_seq_set_client_name(seq, CLIENT);
    port = snd_seq_create_simple_port(seq, PORT,
        SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ | SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
        SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    if (port < 0 || snd_midi_event_new(MESSAGE, &encoder) < 0 || snd_midi_event_new(MESSAGE, &decoder) < 0) {
        snd_seq_close(seq);
        seq = 0;
        return -1;
    }
    snd_midi_event_no_status(decoder, 1);       /* each message with its status byte */
    snd_seq_set_client_pool_input(seq, 1000);
    return 0;
}

/* 1 = a program listens to the port */
int desktop_midi_port_ready(void)
{
    snd_seq_port_info_t *info;
    snd_seq_port_info_alloca(&info);
    return seq && !snd_seq_get_port_info(seq, port, info) && snd_seq_port_info_get_read_use(info) > 0;
}

/* one event's bytes onto the message; a SysEx may come in several */
static void take(const snd_seq_event_t *ev)
{
    if (ev->type == SND_SEQ_EVENT_SYSEX) {
        const uint8_t *p = ev->data.ext.ptr;
        const int n = (int)ev->data.ext.len;
        if (n <= 0)
            return;
        if (p[0] == 0xF0)
            in.len = 0;
        else if (!in.len)
            return;                             /* the rest of one that did not fit */
        if (in.len + n > MESSAGE) {
            in.len = 0;
            return;
        }
        memcpy(in.data + in.len, p, (size_t)n);
        in.len += n;
        in.whole = in.data[in.len - 1] == 0xF7;
        return;
    }
    uint8_t msg[16];
    const long n = snd_midi_event_decode(decoder, msg, sizeof msg, ev);
    if (n <= 0)
        return;                                 /* not MIDI: the sequencer's own events */
    if (msg[0] >= 0xF8 && in.len && !in.whole) {        /* real time inside a SysEx: it may stay there */
        if (in.len < MESSAGE)
            in.data[in.len++] = msg[0];
        return;
    }
    memcpy(in.data, msg, (size_t)n);
    in.len = (int)n;
    in.whole = 1;
}

int desktop_midi_port_read(uint8_t *buf, int max)
{
    snd_seq_event_t *ev;
    while (seq && !in.whole) {
        const int r = snd_seq_event_input(seq, &ev);
        if (r == -ENOSPC)                       /* events were lost: the editor asks again */
            in.len = 0;
        else if (r < 0)
            return 0;
        else
            take(ev);
    }
    if (!in.whole)
        return 0;
    int n = in.len - in.read;
    n = n > max ? max : n;
    memcpy(buf, in.data + in.read, (size_t)n);
    in.read += n;
    if (in.read == in.len)
        in.len = in.read = in.whole = 0;
    return n;
}

void desktop_midi_port_write(const uint8_t *msg, int len)
{
    if (!seq)
        return;
    snd_midi_event_reset_encode(encoder);
    while (len > 0) {
        snd_seq_event_t ev;
        snd_seq_ev_clear(&ev);
        const long n = snd_midi_event_encode(encoder, msg, len, &ev);
        if (n <= 0)
            return;
        msg += n;
        len -= (int)n;
        if (ev.type == SND_SEQ_EVENT_NONE)
            continue;
        snd_seq_ev_set_source(&ev, port);
        snd_seq_ev_set_subs(&ev);
        snd_seq_ev_set_direct(&ev);
        snd_seq_event_output_direct(seq, &ev);  /* a listener that does not keep up loses it, as on a cable */
    }
}

#endif
