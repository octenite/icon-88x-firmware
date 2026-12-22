/*
 * Linker script for the application behind the chained loader: slot A,
 * 0x0800B000, 88 KB (research/BOOTLOADER-PLAN.md section 5, BL4;
 * rebuild/boot/boot_layout.h).
 *
 * The loader jumps here (MSP from +0, reset vector from +4) in exactly the
 * state the vendor bootloader leaves. The image carries the 64-byte header
 * at +0x1C0 (app/app_header.c; length and CRC set by tools/boot_pack.py).
 * It holds no flash-write code at all: requests to the loader go through
 * the RAM request cell, the top 16 bytes of RAM, which are outside RAM here.
 */

ENTRY(Reset_Handler)

MEMORY
{
  FLASH (rx)  : ORIGIN = 0x0800B000, LENGTH = 88K
  RAM   (xrw) : ORIGIN = 0x20000000, LENGTH = 96K - 16
}

_estack = ORIGIN(RAM) + LENGTH(RAM);
_min_stack_size = 0x1000;

SECTIONS
{
  .isr_vector :
  {
    KEEP(*(.isr_vector))
  } >FLASH

  .app_header 0x0800B1C0 :
  {
    KEEP(*(.app_header))
    . = 0x40;
  } >FLASH =0xFF

  .text :
  {
    . = ALIGN(4);
    *(.text .text.*)
    *(.rodata .rodata.*)
    *(.glue_7) *(.glue_7t)
    . = ALIGN(4);
    _etext = .;
  } >FLASH

  .ARM.exidx :
  {
    *(.ARM.exidx* .gnu.linkonce.armexidx.*)
  } >FLASH

  .data :
  {
    . = ALIGN(4);
    _sdata = .;
    *(.data .data.*)
    *(.ramfunc .ramfunc.*)
    . = ALIGN(4);
    _edata = .;
  } >RAM AT>FLASH
  _sidata = LOADADDR(.data);

  .bss (NOLOAD) :
  {
    . = ALIGN(4);
    _sbss = .;
    *(.bss .bss.*)
    *(COMMON)
    . = ALIGN(4);
    _ebss = .;
  } >RAM

  ._stack_check (NOLOAD) :
  {
    . = ALIGN(8);
    . = . + _min_stack_size;
  } >RAM

  /DISCARD/ :
  {
    *(.init) *(.fini) *(.init_array*) *(.fini_array*) *(.preinit_array*)
    *(.flag_writer)
  }

  .ARM.attributes 0 : { *(.ARM.attributes) }
}

ASSERT(ADDR(.isr_vector) == 0x0800B000, "vector table must sit at 0x0800B000 (slot A)")
ASSERT(ADDR(.isr_vector) + SIZEOF(.isr_vector) <= 0x0800B1C0, "vector table overlaps the image header")
ASSERT(ADDR(.app_header) == 0x0800B1C0 && SIZEOF(.app_header) == 0x40, "image header at 0x0800B1C0, 64 bytes")
ASSERT(_sidata + (_edata - _sdata) <= 0x08021000, "image runs past slot A (0x08021000)")
