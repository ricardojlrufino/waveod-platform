/*
 * The GP-150's USB while waveod runs: audio and MIDI through waveod's own USB stack (src/usb), as on the QME-200,
 * over the same ChipIdea controller (qme200/usb_dcd.c). The identity (VID 0x84EF, PID 0x0186, "GP-150", no serial
 * number) is the original's in normal mode, which tools/gp150's updater looks for: USB_IDENT_GP150 selects it in
 * usb/usb_desc.c. Audio is 48 kHz (USB_AUDIO_RATE): see CMakeLists.txt.
 *
 * Interfaces (usb/usb_desc.h): 0 audio control, 1 recording (to the computer), 2 playback, 3 MIDI streaming (the
 * editor's and the update's port). The configuration is picked by GP150_USB_MODE:
 *   USB_MODE_6X4  the original's: 6 in / 4 out;
 *   USB_MODE_8X6  (default) the same plus the USB loop's send (recording 7 / 8) and return (playback 5 / 6): the
 *                 computer as an effects loop (audio.c). Without a return the pedal plays as if it were not there.
 * Not USB_MODE_2X2: it has no MIDI, so no update.
 *
 * Before this the build had one MIDI port and no audio (git history of this file). The USB interrupt must stay
 * above the audio one now, as usb_dcd.c sets it: the isochronous endpoints are served from it.
 */
#include "board/gp150/board.h"
#include "platform/usb.h"
#include "usb/usb_device.h"

#ifndef GP150_USB_MODE
#define GP150_USB_MODE USB_MODE_8X6
#endif

void usb_start(void)
{
    usb_device_init(GP150_USB_MODE);
}

void usb_stop(void)
{
    usb_dcd_connect(0);
}
