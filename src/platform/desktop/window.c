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

static GtkWidget *window, *card, *input, *buffer, *in_gain, *out_gain, *in_level, *out_level, *state, *error, *editor,
                 *open_button;
static struct desktop_card cards[DESKTOP_CARDS_MAX];
static int ncards;
static const char *kept;
static int closed, filling;     /* filling: the widgets are being set by the program */
static char open_error[200];    /* why the browser did not start */

static void save(void)
{
    struct desktop_audio o;
    desktop_audio_current(&o);
    desktop_settings_save(kept, &o, gtk_entry_get_text(GTK_ENTRY(editor)));
}

static void cards_list(void)
{
    struct desktop_card now[DESKTOP_CARDS_MAX];
    struct desktop_audio o;
    desktop_audio_current(&o);
    int n = desktop_cards(now, DESKTOP_CARDS_MAX - 1), chosen = -1;
    for (int i = 0; i < n; i++)
        if (!strcmp(now[i].id, o.card))
            chosen = i;
    if (chosen < 0) {                               /* unplugged, or named on the command line */
        snprintf(now[n].id, sizeof now[n].id, "%s", o.card);
        snprintf(now[n].name, sizeof now[n].name, "%.100s (not listed)", o.card);
        chosen = n++;
    }
    int same = n == ncards;
    for (int i = 0; same && i < n; i++)
        same = !strcmp(now[i].id, cards[i].id) && !strcmp(now[i].name, cards[i].name);
    if (same)
        return;
    filling = 1;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(card));
    for (int i = 0; i < n; i++)
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(card), now[i].name);
    memcpy(cards, now, sizeof now);
    ncards = n;
    gtk_combo_box_set_active(GTK_COMBO_BOX(card), chosen);
    filling = 0;
}

static void changed(GtkWidget *what, gpointer unused)
{
    if (filling)
        return;
    struct desktop_audio o;
    desktop_audio_current(&o);
    int c = gtk_combo_box_get_active(GTK_COMBO_BOX(card));
    if (what == card && c >= 0 && c < ncards)
        snprintf(o.card, sizeof o.card, "%s", cards[c].id);
    else if (what == input)
        o.in = gtk_combo_box_get_active(GTK_COMBO_BOX(input));
    else if (what == buffer)
        o.periods = gtk_combo_box_get_active(GTK_COMBO_BOX(buffer)) + DESKTOP_PERIODS_MIN;
    else if (what == in_gain)
        o.in_gain = (float)pow(10.0, gtk_range_get_value(GTK_RANGE(in_gain)) / 20.0);
    else if (what == out_gain)
        o.out_gain = (float)pow(10.0, gtk_range_get_value(GTK_RANGE(out_gain)) / 20.0);
    desktop_audio_apply(&o);
    save();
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
    char text[128];
    float in, out, worst;
    desktop_audio_levels(&in, &out, &worst);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(in_level), level_of(in));
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(out_level), level_of(out));
    struct desktop_audio o;
    desktop_audio_current(&o);
    snprintf(text, sizeof text, "%s, %d Hz, %.1f ms in and out, load %d%%, %u late blocks",
             desktop_audio_running() ? "Running" : "Stopped", AUDIO_RATE,
             2.0 * o.periods * AUDIO_FRAMES * 1000.0 / AUDIO_RATE,
             (int)(worst / (1e6f * AUDIO_FRAMES / AUDIO_RATE) * 100.0f), (unsigned)audio_late_blocks());
    gtk_label_set_text(GTK_LABEL(state), text);
    gtk_label_set_text(GTK_LABEL(error), desktop_audio_error()[0] ? desktop_audio_error() : open_error);
    return G_SOURCE_CONTINUE;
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

/* cards come and go: looked for again when the window is come back to (it asks the sound server, so not all the time) */
static gboolean focused(GtkWidget *what, GdkEvent *event, gpointer unused)
{
    cards_list();
    return FALSE;
}

int desktop_window_open(const char *file, const char *url)
{
    gtk_disable_setlocale();                /* numbers stay with a point: the engine and the settings file */
    if (!gtk_init_check(0, 0)) {
        fprintf(stderr, "no window: there is no display\n");
        return -1;
    }
    kept = file;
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

    card = row(grid, 0, "Sound card", gtk_combo_box_text_new());
    input = row(grid, 1, "Guitar input", gtk_combo_box_text_new());
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(input), "Input 1 (left)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(input), "Input 2 (right)");
    gtk_combo_box_set_active(GTK_COMBO_BOX(input), o.in);
    buffer = row(grid, 2, "Buffer", gtk_combo_box_text_new());
    for (int n = DESKTOP_PERIODS_MIN; n <= DESKTOP_PERIODS_MAX; n++) {
        char text[32];
        snprintf(text, sizeof text, "%d x %d samples", n, AUDIO_FRAMES);
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(buffer), text);
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(buffer), o.periods - DESKTOP_PERIODS_MIN);
    g_signal_connect(card, "changed", G_CALLBACK(changed), 0);
    g_signal_connect(input, "changed", G_CALLBACK(changed), 0);
    g_signal_connect(buffer, "changed", G_CALLBACK(changed), 0);
    in_gain = row(grid, 3, "Input gain (dB)", scale(o.in_gain));
    out_gain = row(grid, 4, "Output gain (dB)", scale(o.out_gain));
    in_level = row(grid, 5, "Input level", gtk_progress_bar_new());
    out_level = row(grid, 6, "Output level", gtk_progress_bar_new());
    state = wrapped();
    gtk_grid_attach(GTK_GRID(grid), state, 0, 7, 2, 1);
    error = wrapped();
    gtk_grid_attach(GTK_GRID(grid), error, 0, 8, 2, 1);
    gtk_grid_attach(GTK_GRID(grid), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), 0, 9, 2, 1);
    editor = row(grid, 10, "Web editor", gtk_entry_new());
    gtk_entry_set_placeholder_text(GTK_ENTRY(editor), "http://...");
    gtk_entry_set_text(GTK_ENTRY(editor), url);
    g_signal_connect(editor, "changed", G_CALLBACK(editor_changed), 0);
    open_button = gtk_button_new_with_label("Open editor");
    gtk_widget_set_halign(open_button, GTK_ALIGN_END);
    g_signal_connect(open_button, "clicked", G_CALLBACK(open_editor), 0);
    gtk_grid_attach(GTK_GRID(grid), open_button, 1, 11, 1, 1);

    editor_changed(editor, 0);
    cards_list();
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
