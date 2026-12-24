/*
 * waveod-desktop's window, a plain one of the system's (GTK 3): the sound card and its options, the levels and the load,
 * and a button that opens the web editor. A change applies at once and is kept (audio_settings.c). The presets are not
 * edited here: that is the page's job, over the WebSocket.
 *
 * The window runs from the program's own loop, not GTK's.
 */
#define _GNU_SOURCE
#include <gtk/gtk.h>
#include <math.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include "desktop.h"
#include "platform/audio.h"

#define REFRESH_MS  100
#define GAIN_DB     24.0
#define FLOOR_DB    (-60.0)

static GtkWidget *window, *card, *input, *out_card, *output, *buffer, *in_gain, *out_gain, *in_level, *out_level, *state, *error, *editor,
                 *open_button,
                 *start_button, *stop_button, *signals;
/* the two device lists: [0] records, [1] plays */
static struct desktop_card cards[2][DESKTOP_CARDS_MAX];
static int ncards[2], inputs, outputs;          /* inputs, outputs: the channels listed */
static const char *kept, *served;   /* served: the address of the page this program serves, "" = none */
static int closed, filling;     /* filling: the widgets are being set by the program */
static char open_error[200];    /* why the browser did not start */

static void save(void)
{
    struct desktop_audio o;
    desktop_audio_current(&o);
    const char *url = gtk_entry_get_text(GTK_ENTRY(editor));
    desktop_settings_save(kept, &o, strcmp(url, served) ? url : "");    /* the program's own is not kept: its port may change */
}

static void cards_list_of(int out)
{
    struct desktop_card now[DESKTOP_CARDS_MAX];
    struct desktop_audio o;
    desktop_audio_current(&o);
    const char *id = out ? o.out_card : o.card;
    GtkWidget *combo = out ? out_card : card;
    int n = desktop_cards(out, now, DESKTOP_CARDS_MAX - 1), chosen = -1;
    for (int i = 0; i < n; i++)
        if (!strcmp(now[i].id, id))
            chosen = i;
    if (chosen < 0) {                               /* unplugged, or named on the command line */
        snprintf(now[n].id, sizeof now[n].id, "%s", id);
        snprintf(now[n].name, sizeof now[n].name, "%.100s (unplugged)", id);
        chosen = n++;
    }
    int same = n == ncards[out];
    for (int i = 0; same && i < n; i++)
        same = !strcmp(now[i].id, cards[out][i].id) && !strcmp(now[i].name, cards[out][i].name);
    if (same)
        return;
    filling = 1;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(combo));
    for (int i = 0; i < n; i++)
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), now[i].name);
    memcpy(cards[out], now, sizeof now);
    ncards[out] = n;
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), chosen);
    filling = 0;
}

static void cards_list(void)
{
    cards_list_of(0);
    cards_list_of(1);
}

/* the channels of the devices now open: each input, then the output's pairs and each output alone */
static void channels_list(void)
{
    struct desktop_audio o;
    desktop_audio_current(&o);
    char text[48];
    int in, out;
    desktop_audio_channels(&in, &out);
    in = o.in < in ? in : o.in + 1;                 /* a chosen one stays listed while its card is away */
    out = o.out < out ? out : o.out + 1;
    filling = 1;
    if (in != inputs) {
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(input));
        for (int i = 0; i < in; i++) {
            snprintf(text, sizeof text, "Input %d%s", i + 1, in != 2 ? "" : i ? " (right)" : " (left)");
            gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(input), text);
        }
        inputs = in;
    }
    if (out != outputs) {
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(output));
        for (int i = 0; i + 1 < out; i += 2) {
            snprintf(text, sizeof text, "Outputs %d and %d (stereo)", i + 1, i + 2);
            gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(output), text);
        }
        for (int i = 0; i < out; i++) {
            snprintf(text, sizeof text, "Output %d (mono)", i + 1);
            gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(output), text);
        }
        outputs = out;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(input), o.in);
    gtk_combo_box_set_active(GTK_COMBO_BOX(output), o.out_mono ? outputs / 2 + o.out : o.out / 2);
    filling = 0;
}

static void changed(GtkWidget *what, gpointer unused)
{
    if (filling)
        return;
    struct desktop_audio o;
    desktop_audio_current(&o);
    int c = gtk_combo_box_get_active(GTK_COMBO_BOX(card));
    int p = gtk_combo_box_get_active(GTK_COMBO_BOX(out_card)), k = gtk_combo_box_get_active(GTK_COMBO_BOX(output));
    if (what == card && c >= 0 && c < ncards[0])
        snprintf(o.card, sizeof o.card, "%s", cards[0][c].id);
    else if (what == out_card && p >= 0 && p < ncards[1])
        snprintf(o.out_card, sizeof o.out_card, "%s", cards[1][p].id);
    else if (what == output && k >= 0) {
        o.out_mono = k >= outputs / 2;
        o.out = o.out_mono ? k - outputs / 2 : 2 * k;
    } else if (what == input)
        o.in = gtk_combo_box_get_active(GTK_COMBO_BOX(input));
    else if (what == buffer)
        o.periods = gtk_combo_box_get_active(GTK_COMBO_BOX(buffer)) + DESKTOP_PERIODS_MIN;
    else if (what == in_gain)
        o.in_gain = (float)pow(10.0, gtk_range_get_value(GTK_RANGE(in_gain)) / 20.0);
    else if (what == out_gain)
        o.out_gain = (float)pow(10.0, gtk_range_get_value(GTK_RANGE(out_gain)) / 20.0);
    desktop_audio_apply(&o);
    save();
    channels_list();                            /* another device, other channels */
}

static void editor_changed(GtkWidget *what, gpointer unused)
{
    const char *url = gtk_entry_get_text(GTK_ENTRY(editor));
    gtk_widget_set_sensitive(open_button, g_str_has_prefix(url, "http://") || g_str_has_prefix(url, "https://"));
    if (!filling)
        save();
}

/* in the child, before the browser: this process keeps to one CPU (audio.c), which the browser must not inherit */
static void all_cpus(gpointer unused)
{
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int i = 0; i < CPU_SETSIZE; i++)
        CPU_SET(i, &set);
    sched_setaffinity(0, sizeof set, &set);
}

static void open_editor(GtkWidget *what, gpointer unused)
{
    char *argv[] = { "xdg-open", (char *)gtk_entry_get_text(GTK_ENTRY(editor)), 0 };
    GError *e = 0;
    open_error[0] = 0;
    if (!g_spawn_async(0, argv, 0, G_SPAWN_SEARCH_PATH, all_cpus, 0, 0, &e)) {
        snprintf(open_error, sizeof open_error, "%s", e->message);
        g_error_free(e);
    }
}

static double level_of(float x)
{
    double db = x > 0.001f ? 20.0 * log10(x) : FLOOR_DB;
    return db > 0 ? 1.0 : 1.0 - db / FLOOR_DB;
}

static gboolean refresh(gpointer unused)
{
    static unsigned listed;
    if (listed != desktop_cards_changes()) {        /* a card came or left */
        listed = desktop_cards_changes();
        cards_list();
        channels_list();
    }
    char text[128];
    float in, out, worst;
    desktop_audio_levels(&in, &out, &worst);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(in_level), level_of(in));
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(out_level), level_of(out));
    struct desktop_audio o;
    desktop_audio_current(&o);
    const int playing = desktop_audio_playing(), chosen = o.card[0] || o.out_card[0];
    if (playing)
        snprintf(text, sizeof text, "Running, %d Hz, %.1f ms in and out, load %d%%, %u late blocks", AUDIO_RATE,
                 (o.periods + 1) * AUDIO_FRAMES * 1000.0 / AUDIO_RATE,
                 (int)(worst / (1e6f * AUDIO_FRAMES / AUDIO_RATE) * 100.0f), (unsigned)audio_late_blocks());
    else
        snprintf(text, sizeof text, "%s", chosen ? "Stopped" : "Stopped: choose a device");
    /* which channels have sound (above -50 dBFS), held for a second: where the guitar is */
    static float held[DESKTOP_CHANNELS_MAX];
    static int ticks;
    float peaks[DESKTOP_CHANNELS_MAX];
    const int channels = desktop_audio_channel_peaks(0, peaks);
    for (int c = 0; c < channels; c++)
        held[c] = peaks[c] > held[c] ? peaks[c] : held[c];
    if (++ticks >= 10 || !playing) {
        char list[200] = "";
        size_t used = 0;
        for (int c = 0; c < channels; c++) {
            if (held[c] > 0.00316f && used < sizeof list)
                used += (size_t)snprintf(list + used, sizeof list - used, "%s%d (%.0f dB)", used ? ", " : "", c + 1,
                                         20.0 * log10(held[c]));
            held[c] = 0;
        }
        char line[240];
        snprintf(line, sizeof line, "Sound on input: %s", used ? list : playing ? "none" : "-");
        gtk_label_set_text(GTK_LABEL(signals), line);
        ticks = 0;
    }
    gtk_widget_set_sensitive(start_button, chosen && !playing);
    gtk_widget_set_sensitive(stop_button, playing);
    gtk_label_set_text(GTK_LABEL(state), text);
    gtk_label_set_text(GTK_LABEL(error), desktop_audio_error()[0] ? desktop_audio_error() : open_error);
    return G_SOURCE_CONTINUE;
}

static void start_stop(GtkWidget *what, gpointer unused)
{
    desktop_audio_stop(what == stop_button);
    channels_list();
    refresh(0);
}

/* a label and its widget on row `row` */
static GtkWidget *row(GtkWidget *grid, int at, const char *name, GtkWidget *widget)
{
    GtkWidget *label = gtk_label_new(name);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_widget_set_hexpand(widget, TRUE);
    gtk_grid_attach(GTK_GRID(grid), label, 0, at, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), widget, 1, at, 1, 1);
    return widget;
}

static GtkWidget *scale(float gain)
{
    GtkWidget *s = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, -GAIN_DB, GAIN_DB, 0.5);
    gtk_range_set_value(GTK_RANGE(s), gain > 0.0f ? 20.0 * log10(gain) : -GAIN_DB);
    gtk_scale_set_value_pos(GTK_SCALE(s), GTK_POS_RIGHT);
    g_signal_connect(s, "value-changed", G_CALLBACK(changed), 0);
    return s;
}

static GtkWidget *wrapped(void)
{
    GtkWidget *label = gtk_label_new("");
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 48);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    return label;
}

static void destroyed(GtkWidget *what, gpointer unused) { closed = 1; }

/* the sound server's devices may change with no card doing so: looked for again when the window is come back to */
static gboolean focused(GtkWidget *what, GdkEvent *event, gpointer unused)
{
    cards_list();
    return FALSE;
}

int desktop_window_open(const char *file, const char *url, const char *page)
{
    gtk_disable_setlocale();                /* numbers stay with a point: the engine and the settings file */
    if (!gtk_init_check(0, 0)) {
        fprintf(stderr, "no window: there is no display\n");
        return -1;
    }
    kept = file;
    served = page;
    filling = 1;
    struct desktop_audio o;
    desktop_audio_current(&o);
    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window), "waveOD");
    gtk_window_set_default_size(GTK_WINDOW(window), 460, -1);
    gtk_container_set_border_width(GTK_CONTAINER(window), 14);
    g_signal_connect(window, "destroy", G_CALLBACK(destroyed), 0);
    g_signal_connect(window, "focus-in-event", G_CALLBACK(focused), 0);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_container_add(GTK_CONTAINER(window), grid);

    card = row(grid, 0, "Input device", gtk_combo_box_text_new());
    input = row(grid, 1, "Input channel", gtk_combo_box_text_new());
    out_card = row(grid, 2, "Output device", gtk_combo_box_text_new());
    output = row(grid, 3, "Output channels", gtk_combo_box_text_new());
    buffer = row(grid, 4, "Buffer", gtk_combo_box_text_new());
    for (int n = DESKTOP_PERIODS_MIN; n <= DESKTOP_PERIODS_MAX; n++) {
        char text[32];
        snprintf(text, sizeof text, "%d x %d samples", n, AUDIO_FRAMES);
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(buffer), text);
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(buffer), o.periods - DESKTOP_PERIODS_MIN);
    GtkWidget *const combos[] = { card, input, out_card, output, buffer };
    for (int i = 0; i < 5; i++)
        g_signal_connect(combos[i], "changed", G_CALLBACK(changed), 0);
    in_gain = row(grid, 5, "Input gain (dB)", scale(o.in_gain));
    out_gain = row(grid, 6, "Output gain (dB)", scale(o.out_gain));
    in_level = row(grid, 7, "Input level", gtk_progress_bar_new());
    out_level = row(grid, 8, "Output level", gtk_progress_bar_new());
    signals = wrapped();
    gtk_grid_attach(GTK_GRID(grid), signals, 1, 9, 1, 1);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    start_button = gtk_button_new_with_label("Start");
    stop_button = gtk_button_new_with_label("Stop");
    g_signal_connect(start_button, "clicked", G_CALLBACK(start_stop), 0);
    g_signal_connect(stop_button, "clicked", G_CALLBACK(start_stop), 0);
    gtk_box_pack_start(GTK_BOX(buttons), start_button, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(buttons), stop_button, TRUE, TRUE, 0);
    gtk_grid_attach(GTK_GRID(grid), buttons, 0, 10, 2, 1);
    state = wrapped();
    gtk_grid_attach(GTK_GRID(grid), state, 0, 11, 2, 1);
    error = wrapped();
    gtk_grid_attach(GTK_GRID(grid), error, 0, 12, 2, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), 0, 13, 2, 1);
    editor = row(grid, 14, "Web editor", gtk_entry_new());
    gtk_entry_set_placeholder_text(GTK_ENTRY(editor), "http://...");
    gtk_entry_set_text(GTK_ENTRY(editor), url[0] ? url : page);
    g_signal_connect(editor, "changed", G_CALLBACK(editor_changed), 0);
    open_button = gtk_button_new_with_label("Open editor");
    gtk_widget_set_halign(open_button, GTK_ALIGN_END);
    g_signal_connect(open_button, "clicked", G_CALLBACK(open_editor), 0);
    gtk_grid_attach(GTK_GRID(grid), open_button, 1, 15, 1, 1);

    editor_changed(editor, 0);
    cards_list();
    channels_list();
    filling = 0;
    refresh(0);
    g_timeout_add(REFRESH_MS, refresh, 0);
    gtk_widget_show_all(window);
    return 0;
}

int desktop_window_poll(void)
{
    while (!closed && gtk_events_pending())
        gtk_main_iteration_do(FALSE);
    return !closed;
}
