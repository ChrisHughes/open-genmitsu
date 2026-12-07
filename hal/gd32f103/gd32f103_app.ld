/*
 * gd32f103_app.ld — linker script for the open-genmitsu app image.
 *
 * Links into the vendor bootloader's app slot:
 *   0x08006800 .. 0x0801DFFF   (94 KiB = 96,256 B; spec 00 §3, 01 §6)
 * RAM: 20 KiB (GD32F103CBT6).
 *
 * The vector table (.isr_vector) lands at 0x08006800: word0 = initial SP (in
 * SRAM), word1 = Reset_Handler — the vendor bootloader's jump contract
 * (spec 01 §2: checks word0 & 0x2FFE0000 == 0x20000000, sets MSP, jumps).
 * SystemInit sets SCB->VTOR = 0x08000000 | 0x6800.
 *
 * No /DISCARD/ of libc/libm/libgcc (that CubeIDE quirk would drop newlib);
 * dead code is removed by -ffunction-sections/-fdata-sections + --gc-sections.
 */
ENTRY(Reset_Handler)

_estack = ORIGIN(RAM) + LENGTH(RAM);
_Min_Heap_Size  = 0x400;   /* 1 KiB heap  (banner test uses none) */
_Min_Stack_Size = 0x800;   /* 2 KiB stack */

MEMORY
{
  RAM  (xrw) : ORIGIN = 0x20000000, LENGTH = 20K
  FLASH(rx)  : ORIGIN = 0x08006800, LENGTH = 0x17800   /* ends exactly at 0x0801DFFF */
}

SECTIONS
{
  .isr_vector : { . = ALIGN(4); KEEP(*(.isr_vector)) . = ALIGN(4); } >FLASH

  .text :
  {
    . = ALIGN(4);
    *(.text) *(.text*) *(.glue_7) *(.glue_7t) *(.eh_frame)
    KEEP (*(.init)) KEEP (*(.fini))
    . = ALIGN(4); _etext = .;
  } >FLASH

  .rodata : { . = ALIGN(4); *(.rodata) *(.rodata*) . = ALIGN(4); } >FLASH

  .ARM.extab : { . = ALIGN(4); *(.ARM.extab* .gnu.linkonce.armextab.*) . = ALIGN(4); } >FLASH
  .ARM : { . = ALIGN(4); __exidx_start = .; *(.ARM.exidx*) __exidx_end = .; . = ALIGN(4); } >FLASH

  .preinit_array : { . = ALIGN(4); PROVIDE_HIDDEN(__preinit_array_start = .); KEEP(*(.preinit_array*)) PROVIDE_HIDDEN(__preinit_array_end = .); . = ALIGN(4); } >FLASH
  .init_array : { . = ALIGN(4); PROVIDE_HIDDEN(__init_array_start = .); KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array*)) PROVIDE_HIDDEN(__init_array_end = .); . = ALIGN(4); } >FLASH
  .fini_array : { . = ALIGN(4); PROVIDE_HIDDEN(__fini_array_start = .); KEEP(*(SORT(.fini_array.*))) KEEP(*(.fini_array*)) PROVIDE_HIDDEN(__fini_array_end = .); . = ALIGN(4); } >FLASH

  _sidata = LOADADDR(.data);
  .data :
  {
    . = ALIGN(4); _sdata = .;
    *(.data) *(.data*) *(.RamFunc) *(.RamFunc*)
    . = ALIGN(4); _edata = .;
  } >RAM AT> FLASH

  . = ALIGN(4);
  .bss :
  {
    _sbss = .; __bss_start__ = _sbss;
    *(.bss) *(.bss*) *(COMMON)
    . = ALIGN(4); _ebss = .; __bss_end__ = _ebss;
  } >RAM

  ._user_heap_stack :
  {
    . = ALIGN(8);
    PROVIDE ( end = . ); PROVIDE ( _end = . );
    . = . + _Min_Heap_Size;
    . = . + _Min_Stack_Size;
    . = ALIGN(8);
  } >RAM

  .ARM.attributes 0 : { *(.ARM.attributes) }
}