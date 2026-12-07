/*
 * Minimal GP-150 firmware: code and constants in the ITCM, stack in the DTCM, audio DMA buffers in the first
 * 16 KB of the OCRAM (non-cacheable, qme200/system.c). The windows of the effect modules (fx.c) stay free. The SDRAM image is a marker only, so the application
 * header keeps the shape of the original's (two images).
 */
MEMORY
{
  ITCM      (rwx) : ORIGIN = 0x00000000, LENGTH = 0x0003e000     /* effect code windows from 0x3e200 */
  OCRAM_DMA (rw)  : ORIGIN = 0x20200000, LENGTH = 0x00004000
  OCRAM     (rw)  : ORIGIN = 0x20258000, LENGTH = 0x00020000     /* after the effect windows */
  SDRAM     (rwx) : ORIGIN = 0x80000000, LENGTH = 0x00001000
}

ENTRY(reset_handler)

SECTIONS
{
  .itcm :
  {
    KEEP(*(.vectors))
    *(.text .text.*)
    *(.rodata .rodata.*)
    *(.data .data.*)
    . = ALIGN(4);
  } > ITCM

  .sdram :
  {
    LONG(0x30353147); LONG(0x4E494D2D);     /* "G150-MIN" */
    . = ALIGN(32);
  } > SDRAM

  .dma_buffers (NOLOAD) : { *(.dma_buffers) } > OCRAM_DMA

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
