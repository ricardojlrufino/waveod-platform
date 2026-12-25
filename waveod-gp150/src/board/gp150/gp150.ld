/*
 * Minimal GP-150 firmware: code and constants in the ITCM, stack in the DTCM, audio DMA buffers in the first
 * 16 KB of the OCRAM (non-cacheable, qme200/system.c). The memory of the effect modules (fx.c) stays free.
 * LVGL and the screen (code, fonts, icons) run from the SDRAM: the bootloader copies the second image there, as it
 * does with the original's 5 MB one. That code is reachable only after system_memory_init.
 */
MEMORY
{
  ITCM      (rwx) : ORIGIN = 0x00000000, LENGTH = 0x00020000     /* the effect blocks' code from there (fx.c) */
  OCRAM_DMA (rw)  : ORIGIN = 0x20200000, LENGTH = 0x00004000
  OCRAM     (rw)  : ORIGIN = 0x20258000, LENGTH = 0x00020000     /* after the effect windows */
  USB_RAM   (rw)  : ORIGIN = 0x20278000, LENGTH = 0x00008000     /* non-cacheable (system.c, region 9) */
  SDRAM     (rwx) : ORIGIN = 0x80000000, LENGTH = 0x00200000
  SDRAM_VFX (rw)  : ORIGIN = 0x80200000, LENGTH = 0x00200000     /* the user's effects (vfx.c) */
  SDRAM_BSS (rw)  : ORIGIN = 0x80400000, LENGTH = 0x00100000     /* the effect blocks' memory from 0x80500000 (fx.c) */
  SDRAM_LOOP (rw) : ORIGIN = 0x82000000, LENGTH = 0x01000000     /* the looper's (system.c, region 10) */
}

ENTRY(reset_handler)

SECTIONS
{
  /* first, so these files' sections are not taken by .itcm below */
  .sdram :
  {
    LONG(0x30353147); LONG(0x4E494D2D);     /* "G150-MIN" */
    __sdram_code = .;
    *liblvgl_gp150.a:(.text .text.* .rodata .rodata.*)
    *ui/gp150/*(.text .text.* .rodata .rodata.*)
    *ui/images/icons.c*(.text .text.* .rodata .rodata.*)
    *engine/gp150/box_msgs.c*(.text .text.* .rodata .rodata.*)     /* the web editor's server */
    *src/editor/*(.text .text.* .rodata .rodata.*)
    *(.sdram_text .sdram_text.*)
    *(.sdram_const .sdram_const.*)
    . = ALIGN(32);
  } > SDRAM

  .itcm :
  {
    KEEP(*(.vectors))
    *(.text .text.*)
    *(.rodata .rodata.*)
    *(.data .data.*)
    . = ALIGN(4);
  } > ITCM

  .vfx_bss (NOLOAD) : { *(.vfx_bss) } > SDRAM_VFX

  .sdram_bss (NOLOAD) :
  {
    __sdram_bss_start = .;
    *(.sdram_bss)
    *engine/gp150/box_msgs.c*(.bss .bss.*)     /* the web editor's buffers: the OCRAM has no room for them */
    *src/editor/*(.bss .bss.*)
    . = ALIGN(4);
    __sdram_bss_end = .;
  } > SDRAM_BSS

  .looper (NOLOAD) : { *(.looper) } > SDRAM_LOOP

  .dma_buffers (NOLOAD) : { *(.dma_buffers) } > OCRAM_DMA

  .usb_dma (NOLOAD) : { *(.usb_dma) } > USB_RAM

  .bss (NOLOAD) :
  {
    . = ALIGN(8);
    __bss_start = .;
    *(.bss .bss.* COMMON)
    . = ALIGN(4);
    __bss_end = .;
  } > OCRAM

  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) *(.ARM.attributes) }
}
