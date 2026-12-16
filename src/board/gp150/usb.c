/*
 * The GP-150's USB while waveod runs: one MIDI port, so that the computer can send the pedal to the update mode
 * (update_midi.c). The vendor and product ids are the original's in normal mode (84ef:0186) and the name starts with
 * "GP-150": the updater (tools/gp150) finds the pedal by both. No audio interfaces.
 *
 * The controller and the MIDI class are waveod's (qme200/usb_dcd.c, usb/usb_midi.c); here are the descriptors and the
 * standard requests. The USB interrupt runs below the audio one.
 */
#include "board/gp150/board.h"
#include "board/gp150/rt1062/board.h"
#include "board/qme200/regs.h"
#include "platform/usb.h"
#include "usb/usb_desc.h"
#include "usb/usb_midi.h"

#define USB_OTG1_IRQ 113
#define EP0_SIZE     64
#define DIR_IN       0x80

enum { GET_STATUS = 0, CLEAR_FEATURE = 1, SET_FEATURE = 3, SET_ADDRESS = 5, GET_DESCRIPTOR = 6,
       GET_CONFIGURATION = 8, SET_CONFIGURATION = 9, GET_INTERFACE = 10, SET_INTERFACE = 11 };
enum { DESC_DEVICE = 1, DESC_CONFIG = 2, DESC_STRING = 3, DESC_QUALIFIER = 6 };

static const uint8_t device_desc[18] = {
    18, 1, 0x00, 0x02, 0, 0, 0, EP0_SIZE, 0xef, 0x84, 0x86, 0x01, 0x00, 0x01, 1, 2, 0, 1,
};
static const uint8_t qualifier_desc[10] = { 10, 6, 0x00, 0x02, 0, 0, 0, EP0_SIZE, 1, 0 };

#define CONFIG_LEN 101
static const uint8_t config_desc[CONFIG_LEN] = {
    9, 2, CONFIG_LEN, 0, 2, 1, 0, 0xc0, 50,                  /* configuration: 2 interfaces, self powered */
    9, 4, 0, 0, 0, 1, 1, 0, 0,                               /* audio control (no audio: the MIDI class needs it) */
    9, 0x24, 1, 0x00, 0x01, 9, 0, 1, 1,
    9, 4, 1, 0, 2, 1, 3, 0, 0,                               /* MIDI streaming */
    7, 0x24, 1, 0x00, 0x01, 0x41, 0x00,
    6, 0x24, 2, 1, 1, 0,                                     /* jacks: in embedded 1, external 2 */
    6, 0x24, 2, 2, 2, 0,
    9, 0x24, 3, 1, 3, 1, 2, 1, 0,                            /* out embedded 3, external 4 */
    9, 0x24, 3, 2, 4, 1, 1, 1, 0,
    9, 5, USB_EP_MIDI_OUT, 2, 0x00, 0x02, 0, 0, 0,
    5, 0x25, 1, 1, 1,
    9, 5, USB_EP_MIDI_IN, 2, 0x00, 0x02, 0, 0, 0,
    5, 0x25, 1, 1, 3,
};

static const char *const strings[] = { 0, "Valeton", "GP-150" };

static struct {
    uint8_t configured;
    uint16_t length;                        /* of the request in progress */
    uint8_t buf[64];
} dev;

static void status_in(void) { usb_dcd_xfer(0x80, 0, 0); }

/* data stage IN, then the host's zero-length OUT as the status stage */
static void reply(const void *data, uint32_t len)
{
    if (len > dev.length)
        len = dev.length;
    usb_dcd_xfer(0x80, data, len);
    if (len < dev.length && len && len % EP0_SIZE == 0)
        usb_dcd_xfer(0x80, 0, 0);
    usb_dcd_xfer(0x00, 0, 0);
}

static uint32_t string_desc(int index)
{
    if (index == 0) {                       /* language: US English */
        dev.buf[0] = 4, dev.buf[1] = 3, dev.buf[2] = 0x09, dev.buf[3] = 0x04;
        return 4;
    }
    if (index >= (int)(sizeof strings / sizeof strings[0]))
        return 0;
    uint32_t n = 2;
    for (const char *c = strings[index]; *c && n + 2 <= sizeof dev.buf; c++) {
        dev.buf[n++] = (uint8_t)*c;
        dev.buf[n++] = 0;
    }
    dev.buf[0] = (uint8_t)n;
    dev.buf[1] = 3;
    return n;
}

static void configure(int on)
{
    if (dev.configured)
        usb_midi_stop();
    dev.configured = (uint8_t)on;
    if (on)
        usb_midi_start();
}

static int request(const uint8_t raw[8])
{
    uint8_t type = raw[0], ep = raw[4];
    uint16_t value = (uint16_t)(raw[2] | raw[3] << 8);
    dev.length = (uint16_t)(raw[6] | raw[7] << 8);
    if (type & 0x60)                        /* class and vendor requests: none */
        return -1;
    switch (raw[1]) {
    case GET_STATUS:
        dev.buf[0] = (type & 0x1f) == 0;    /* self powered */
        dev.buf[1] = 0;
        reply(dev.buf, 2);
        return 0;
    case CLEAR_FEATURE:
    case SET_FEATURE:
        if ((type & 0x1f) == 2 && (ep & 0x0f))
            usb_dcd_stall(ep, raw[1] == SET_FEATURE);
        status_in();
        return 0;
    case SET_ADDRESS:
        usb_dcd_set_address((uint8_t)(value & 127));
        status_in();
        return 0;
    case GET_DESCRIPTOR: {
        int kind = value >> 8;
        if (kind == DESC_DEVICE)
            reply(device_desc, sizeof device_desc);
        else if (kind == DESC_CONFIG && !(value & 0xff))
            reply(config_desc, sizeof config_desc);
        else if (kind == DESC_QUALIFIER)
            reply(qualifier_desc, sizeof qualifier_desc);
        else if (kind == DESC_STRING) {
            uint32_t n = string_desc(value & 0xff);
            if (!n)
                return -1;
            reply(dev.buf, n);
        } else {
            return -1;
        }
        return 0;
    }
    case GET_CONFIGURATION:
        dev.buf[0] = dev.configured;
        reply(dev.buf, 1);
        return 0;
    case SET_CONFIGURATION:
        if (value > 1)
            return -1;
        configure(value);
        status_in();
        return 0;
    case GET_INTERFACE:
        dev.buf[0] = 0;
        reply(dev.buf, 1);
        return 0;
    case SET_INTERFACE:
        if (value)
            return -1;
        status_in();
        return 0;
    }
    return -1;
}

static void on_setup(const uint8_t raw[8])
{
    if (request(raw) < 0)
        usb_dcd_stall(0x00, 1);
}

static void on_done(uint8_t ep, const uint8_t *data, uint32_t len, int ok)
{
    if (ep == USB_EP_MIDI_OUT || ep == USB_EP_MIDI_IN)
        usb_midi_xfer_done(ep, data, len, ok);
}

static void on_reset(void)
{
    dev.configured = 0;
    usb_midi_stop();
    usb_dcd_ep_open(0x00, USB_EP_CONTROL, EP0_SIZE, 1);
    usb_dcd_ep_open(0x80, USB_EP_CONTROL, EP0_SIZE, 2);
}

static void on_suspend(int suspended) { (void)suspended; }

static const struct usb_dcd_events events = { on_reset, on_setup, on_done, on_suspend, usb_midi_service };

void usb_start(void)
{
    usb_midi_init();
    usb_dcd_init(&events);
    R8(NVIC_IPR + USB_OTG1_IRQ) = 0x40;     /* usb_dcd.c puts it above the audio (0x20); here nothing is isochronous */
    on_reset();
    usb_dcd_connect(1);
}

void usb_stop(void)
{
    usb_dcd_connect(0);
}
