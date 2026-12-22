/*
 * Linker script for the rebuilt Artist 88X application (AT32F403ARCT7).
 *
 * The vendor bootloader owns 0x08000000-0x08005FFF and jumps to the image at
 * 0x08006000 (MSP from +0, reset vector from +4). The bootloader's block
 * counter limits an upload to 256 blocks of 512 bytes, so the image may not
 * exceed 128 KiB: the FLASH region below is exactly that, and an oversize
 * image fails to link ("region `FLASH' overflowed").
 *
 * Everything from 0x08026000 up is either erased by every iMap update
 * (up to 0x08037FFF) or holds the settings pages (0x0803D000-0x0803FFFF);
 * nothing is linked there.
 */

ENTRY(Reset_Handler)

MEMORY
{
  FLASH (rx)  : ORIGIN = 0x08006000, LENGTH = 128K
  RAM   (xrw) : ORIGIN = 0x20000000, LENGTH = 96K
}

_estack = ORIGIN(RAM) + LENGTH(RAM);
_min_stack_size = 0x1000;

SECTIONS
{
  .isr_vector :
  {
    KEEP(*(.isr_vector))
  } >FLASH

  /* The update-flag writer, the only code that can unlock flash
   * (drivers/update_flag.h): at a fixed address, padded to a fixed 256-byte
   * window with 0xFF, so flash_guard.py can check the window by address and
   * by its pinned SHA-256 on the bare .bin. */
  .flag_writer 0x08006200 :
  {
    KEEP(*(.flag_writer))
    . = 0x100;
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
  }

  .ARM.attributes 0 : { *(.ARM.attributes) }
}

ASSERT(ADDR(.isr_vector) == 0x08006000, "vector table must sit at 0x08006000")
ASSERT(ADDR(.isr_vector) + SIZEOF(.isr_vector) <= 0x08006200, "vector table overlaps the flag-writer window")
ASSERT(ADDR(.flag_writer) == 0x08006200 && SIZEOF(.flag_writer) == 0x100,
       "the flag writer must fill exactly the window 0x08006200-0x080062FF")
ASSERT(_sidata + (_edata - _sdata) <= 0x08026000, "image runs past 0x08026000")
