/* The F405 has one flash bank. All handlers, flash operations and their
 * constants run in SRAM while programming. The reset stub copies this .data
 * section using the standard Cube startup. A RAM vector mirror is installed
 * before interrupts are enabled. */
ENTRY(Reset_Handler)
MEMORY
{
  FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 48K
  RAM (rwx)  : ORIGIN = 0x20000200, LENGTH = 128K - 512
}
_estack = ORIGIN(RAM) + LENGTH(RAM);
SECTIONS
{
  .isr_vector : { KEEP(*(.isr_vector)) } > FLASH
  .reset : {
    KEEP(*(.text.Reset_Handler))
    . = ALIGN(4);
  } > FLASH
  .data : {
    . = ALIGN(4);
    _sdata = .;
    *(.text .text.* .gnu.linkonce.t.*)
    *(.rodata .rodata.* .gnu.linkonce.r.*)
    *(.glue_7 .glue_7t .eh_frame*)
    KEEP(*(.init)) KEEP(*(.fini))
    . = ALIGN(4);
    __preinit_array_start = .; KEEP(*(.preinit_array*)) __preinit_array_end = .;
    __init_array_start = .; KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array)) __init_array_end = .;
    __fini_array_start = .; KEEP(*(SORT(.fini_array.*))) KEEP(*(.fini_array)) __fini_array_end = .;
    *(.data .data.*)
    . = ALIGN(4);
    _edata = .;
  } > RAM AT> FLASH
  _sidata = LOADADDR(.data);
  .bss (NOLOAD) : {
    . = ALIGN(4);
    _sbss = .;
    *(.bss .bss.* COMMON)
    . = ALIGN(8);
    _ebss = .; _end = .; end = .;
  } > RAM
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.note*) *(.comment*) }
  .ARM.attributes 0 : { *(.ARM.attributes) }
  ASSERT(SIZEOF(.isr_vector) <= 512, "RAM vector mirror overflow")
  ASSERT(_end + 16384 <= _estack, "insufficient boot stack")
}
