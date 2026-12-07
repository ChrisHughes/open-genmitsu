/*
 * open3018_spike.ld — spike linker script
 * GD32F103 (STM32F103xB-class, 128 KB flash / 20 KB RAM), app linked into the
 * vendor-bootloader app slot.
 *
 * Flash map (docs/spec/00 §3):
 *   0x08000000-0x080067FF  vendor bootloader (kept as-is, never overwritten)
 *   0x08006800-0x0801DFFF  app slot  (94 KiB = 96,256 B)  <- this link region
 *   0x0801E000-0x0801E7FF  grblHAL NVS pages (2 x 1 KiB, read by Src/flash.c)
 *   0x0801E800-0x0801F0FF  free
 *   0x0801F108             vendor update flag word (do not touch)
 *   0x0801F200-0x0801FFFF  free tail
 *
 * Vector table lands at 0x08006800 — the vendor bootloader contract
 * (docs/spec/01 §2/§6): word0 = initial SP (must be in SRAM: & 0x2FFE0000 ==
 * 0x20000000), word1 = reset handler. SystemInit sets
 * SCB->VTOR = 0x08000000 | VECT_TAB_OFFSET with VECT_TAB_OFFSET = 0x6800.
 */

ENTRY(Reset_Handler)

_estack = ORIGIN(RAM) + LENGTH(RAM);

_Min_Heap_Size  = 0x800;   /* 2 KiB heap  */
_Min_Stack_Size = 0x800;   /* 2 KiB stack */

MEMORY
{
  RAM  (xrw) : ORIGIN = 0x20000000, LENGTH = 20K
  FLASH(rx)  : ORIGIN = 0x08006800, LENGTH = 0x17800   /* ends exactly at 0x0801DFFF */
}

/* grblHAL flash-NVS backend (Src/flash.c) reads these as absolute symbols:
   &_EEPROM_Emul_Start -> region base, &_EEPROM_Emul_Sector -> page count.
   2 x 1 KiB pages (xB density page = 1 KiB) >= NVS_SIZE (1536). Region sits
   outside the app slot and clear of the vendor flag word @ 0x0801F108. */
_EEPROM_Emul_Start  = 0x0801E000;
_EEPROM_Emul_Sector = 2;

SECTIONS
{
  .isr_vector :
  {
    . = ALIGN(4);
    KEEP(*(.isr_vector))
    . = ALIGN(4);
  } >FLASH

  .text :
  {
    . = ALIGN(4);
    *(.text)
    *(.text*)
    *(.glue_7)
    *(.glue_7t)
    *(.eh_frame)
    KEEP (*(.init))
    KEEP (*(.fini))
    . = ALIGN(4);
    _etext = .;
  } >FLASH

  .rodata :
  {
    . = ALIGN(4);
    *(.rodata)
    *(.rodata*)
    . = ALIGN(4);
  } >FLASH

  .ARM.extab : { . = ALIGN(4); *(.ARM.extab* .gnu.linkonce.armextab.*) . = ALIGN(4); } >FLASH
  .ARM : { . = ALIGN(4); __exidx_start = .; *(.ARM.exidx*) __exidx_end = .; . = ALIGN(4); } >FLASH

  .preinit_array :
  {
    . = ALIGN(4);
    PROVIDE_HIDDEN (__preinit_array_start = .);
    KEEP (*(.preinit_array*))
    PROVIDE_HIDDEN (__preinit_array_end = .);
    . = ALIGN(4);
  } >FLASH
  .init_array :
  {
    . = ALIGN(4);
    PROVIDE_HIDDEN (__init_array_start = .);
    KEEP (*(SORT(.init_array.*)))
    KEEP (*(.init_array*))
    PROVIDE_HIDDEN (__init_array_end = .);
    . = ALIGN(4);
  } >FLASH
  .fini_array :
  {
    . = ALIGN(4);
    PROVIDE_HIDDEN (__fini_array_start = .);
    KEEP (*(SORT(.fini_array.*)))
    KEEP (*(.fini_array*))
    PROVIDE_HIDDEN (__fini_array_end = .);
    . = ALIGN(4);
  } >FLASH

  _sidata = LOADADDR(.data);

  .data :
  {
    . = ALIGN(4);
    _sdata = .;
    *(.data)
    *(.data*)
    *(.RamFunc)
    *(.RamFunc*)
    . = ALIGN(4);
    _edata = .;
  } >RAM AT> FLASH

  . = ALIGN(4);
  .bss :
  {
    _sbss = .;
    __bss_start__ = _sbss;
    *(.bss)
    *(.bss*)
    *(COMMON)
    . = ALIGN(4);
    _ebss = .;
    __bss_end__ = _ebss;
  } >RAM

  ._user_heap_stack :
  {
    . = ALIGN(8);
    PROVIDE ( end = . );
    PROVIDE ( _end = . );
    . = . + _Min_Heap_Size;
    . = . + _Min_Stack_Size;
    . = ALIGN(8);
  } >RAM

  .ARM.attributes 0 : { *(.ARM.attributes) }

  /* NOTE: deliberately NO /DISCARD/ of libc.a/libm.a/libgcc.a (a CubeIDE
     quirk present in STM32F103RCTX_FLASH.ld that would discard newlib
     members). Dead-code removal is handled by -ffunction-sections
     -fdata-sections + -Wl,--gc-sections instead. */
}