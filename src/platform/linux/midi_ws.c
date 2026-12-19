/*
 * The USB MIDI port the editor's link (editor/link.c) uses, on the WebSocket (ws.c) and on the panel's serial line (link.c): the same five
 * calls as usb/usb_midi.c, for the builds that have no USB device. A page or the panel is the one that is "connected"; answers go
 * where the last request came from (the page, when both are there and nothing was heard yet).
 */
#include "usb/usb_midi.h"
#include "platform/linux/ws.h"

/* link.c's; the host tests (no panel line) leave them out */
int panel_editor_ready(void) __attribute__((weak));
int panel_editor_read(uint8_t *buf, int max) __attribute__((weak));
int panel_editor_write(const uint8_t *msg, int len) __attribute__((weak));
int panel_editor_free(void) __attribute__((weak));

static int from_panel;

static int panel_up(void) { return panel_editor_ready && panel_editor_ready(); }

int usb_midi_ready(void) { return ws_ready() || panel_up(); }

int usb_midi_read(uint8_t *buf, int max)
{
    int n = ws_read(buf, max);
    if (n > 0) {
        from_panel = 0;
        return n;
    }
    n = panel_up() ? panel_editor_read(buf, max) : 0;
    if (n > 0)
        from_panel = 1;
    return n;
}

static int to_panel(void) { return panel_up() && (from_panel || !ws_ready()); }

int usb_midi_write(const uint8_t *msg, int len) { return to_panel() ? panel_editor_write(msg, len) : ws_write(msg, len); }
int usb_midi_tx_free(void) { return to_panel() ? panel_editor_free() : ws_tx_free(); }
uint32_t usb_midi_tx_stalled_ms(void) { return 0; }       /* the socket takes what it can; a page that is gone is dropped */
