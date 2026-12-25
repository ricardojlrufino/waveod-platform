/*
 * Start-up of the GP-150 minimal application.
 *
 * The bootloader copies the ITCM image to 0x0 and the SDRAM image to 0x80000000 and jumps to the reset vector
 * without setting SP. Before anything else the update request word is written: the bootloader reads it after a
 * reset and never clears it, so every restart of this application (watchdog, fault, lockup, A + B) ends in the
 * update mode. A power cycle clears the word and starts the application again.
 */
#include "board/gp150/rt1062/board.h"
#include "board/qme200/regs.h"
#include <stdint.h>

extern uint32_t __bss_start[], __bss_end[];

int main(void);
void reset_handler(void);
void reset_c(void);

void fault_entry(void);             /* qme200/safety.c: restarts the chip */
void systick_handler(void);         /* qme200/time.c */
void audio_irq(void);               /* gp150/audio.c */
void bt_dma_irq(void);              /* gp150/bt.c */
void lpuart1_irq(void);             /* qme200/midi_hw.c */
void usb_otg1_irq(void);            /* qme200/usb_dcd.c */

__attribute__((section(".vectors"), used))
const void *const vectors[176] = {
    (const void *)0x20008000,
    (const void *)reset_handler,
    [2 ... 14] = (const void *)fault_entry,
    [15] = (const void *)systick_handler,
    [16 ... 16 + 3] = (const void *)fault_entry,
    [16 + 5 ... 16 + 9] = (const void *)fault_entry,
    [16 + 4] = (const void *)bt_dma_irq,        /* eDMA channel 4 */
    [16 + 10] = (const void *)audio_irq,        /* eDMA channels 10 / 26 */
    [27 ... 128] = (const void *)fault_entry,
    [16 + 20] = (const void *)lpuart1_irq,       /* the jack's MIDI IN */
    [16 + 113] = (const void *)usb_otg1_irq,
    [130 ... 175] = (const void *)fault_entry,
};

__attribute__((naked))
void reset_handler(void)
{
    __asm volatile(
        "cpsid i\n"
        "movw r0, #0x4000\n"                    /* BOOT_REQUEST = BOOT_REQUEST_UPDATE */
        "movt r0, #0x400a\n"
        "movw r1, #0x5a5a\n"
        "movt r1, #0x5a5a\n"
        "str r1, [r0]\n"
        "dsb\n"
        "movw r0, #0x8000\n"
        "movt r0, #0x2000\n"
        "msr msp, r0\n"
        "movs r1, #0\n"
        "msr control, r1\n"
        "isb\n"
        "mov sp, r0\n"
        "b.w reset_c\n");
}

__attribute__((used)) void reset_c(void)
{
    system_early_init();
    for (uint32_t *p = __bss_start; p < __bss_end; p++)
        *p = 0;
    main();
    for (;;) {}
}
