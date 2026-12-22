/* The application behind the UNIFIED bootloader (research/UNIFIED-BOOTLOADER-DESIGN.md 1, 7): linked at
 * 0x08006000 (stock's address) with the image header at 0x080061C0 and the pinned flag writer at
 * 0x08006200 (the plain image's window), so the same image enters update mode behind either bootloader.
 * Then the two pinned settings windows: the debounce writer 0x08006300-0x080064FF and (M6) the
 * stock-settings writer 0x08006500-0x080067FF; .text from 0x08006800. */
/*
 * Linker script for the application behind the chained loader: slot A,
 * (derived from at32f403arct7_slot.ld, which is for 0x0800B000, 88 KB; research/BOOTLOADER-PLAN.md section 5, BL4;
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
  FLASH (rx)  : ORIGIN = 0x08006000, LENGTH = 96K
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

  .app_header 0x080061C0 :
  {
    KEEP(*(.app_header))
    . = 0x40;
  } >FLASH =0xFF

  .flag_writer 0x08006200 :
  {
    KEEP(*(.flag_writer))
    . = 0x100;
  } >FLASH =0xFF

  /* The settings record writer and reader (drivers/settings_store.h;
   * DEBOUNCE-DESIGN DB4-DB5): exactly 0x08006300-0x080064FF, pinned by
   * flash_guard.py. Blank (0xFF) in images that do not link it. */
  .settings_writer 0x08006300 :
  {
    KEEP(*(.settings_writer))
    . = 0x200;
  } >FLASH =0xFF

  /* The stock-settings writer and the pages' reader
   * (drivers/stock_settings_store.h; M6-PLAN D-M6-1, SAFETY 19b as changed
   * on 2026-12-21): exactly 0x08006500-0x080067FF, pinned by flash_guard.py.
   * Blank (0xFF) in images that do not link it. The application's .text
   * starts after it (0x08006800, was 0x08006500 before M6). */
  .stock_settings_writer 0x08006500 :
  {
    KEEP(*(.stock_settings_writer))
    . = 0x300;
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

ASSERT(ADDR(.isr_vector) == 0x08006000, "vector table must sit at 0x08006000 (slot A, stock's address)")
ASSERT(ADDR(.isr_vector) + SIZEOF(.isr_vector) <= 0x080061C0, "vector table overlaps the image header")
ASSERT(ADDR(.app_header) == 0x080061C0 && SIZEOF(.app_header) == 0x40, "image header at 0x080061C0, 64 bytes")
ASSERT(ADDR(.flag_writer) == 0x08006200 && SIZEOF(.flag_writer) == 0x100, "the flag writer must fill exactly the window 0x08006200-0x080062FF")
ASSERT(ADDR(.settings_writer) == 0x08006300 && SIZEOF(.settings_writer) == 0x200, "the settings writer must fill exactly the window 0x08006300-0x080064FF")
ASSERT(ADDR(.stock_settings_writer) == 0x08006500 && SIZEOF(.stock_settings_writer) == 0x300, "the stock-settings writer must fill exactly the window 0x08006500-0x080067FF")
ASSERT(_sidata + (_edata - _sdata) <= 0x0801E000, "image runs past 48 sectors (the largest a swap moves)")
