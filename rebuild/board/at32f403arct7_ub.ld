/* The unified bootloader at 0x08000000, 24 KB (research/UNIFIED-BOOTLOADER-DESIGN.md section 2):
 * vectors, .boot_s0 (boot/ub_entry.c), the header, the pinned flag writer
 * (boot/ub_flag.c) at 0x08000200, the pinned flash driver at 0x08000300, then the rest.
 * It must end below 0x08006000, where slot A (stock's address) begins. */
/*
 * Linker script for the chained loader at 0x08000000 (position B,
 * research/BOOTLOADER-PLAN.md section 5; rebuild/boot/boot_layout.h).
 *
 * First sector, 0x08000000-0x080067FF:
 *   0x08000000  vectors (16 core entries; the loader enables no interrupt)
 *   0x08000040  .boot_s0: self-check, fault handler, CRC (boot/entry.c),
 *               self-contained, at most 0x180 bytes
 *   0x080001C0  image header (64 bytes; length and CRC set by boot_pack.py)
 *   0x08000200  the update-flag writer, the same reviewed 256 bytes as in
 *               the application (drivers/update_flag.c, flash_guard.py)
 *   0x08000300  .boot_flash: the flash driver (boot/flash_drv.c), a fixed
 *               0x300-byte window padded with 0xFF, pinned by flash_guard.py
 *   0x08000600  everything else, on into the following sectors
 * The region is 20 KB: an oversize loader fails to link.
 *
 * RAM ends 16 bytes below the top: the request cell (boot/boot_cell.h).
 */

ENTRY(boot_reset)

MEMORY
{
  FLASH (rx)  : ORIGIN = 0x08000000, LENGTH = 24K
  RAM   (xrw) : ORIGIN = 0x20000000, LENGTH = 96K - 16
}

_estack = ORIGIN(RAM) + LENGTH(RAM);
_min_stack_size = 0x1000;

SECTIONS
{
  .boot_vectors 0x08000000 :
  {
    KEEP(*(.boot_vectors))
  } >FLASH

  .boot_s0 0x08000040 :
  {
    KEEP(*(.boot_s0 .boot_s0.*))
    . = ALIGN(4);
  } >FLASH

  .boot_header 0x080001C0 :
  {
    KEEP(*(.boot_header))
    . = 0x40;
  } >FLASH =0xFF

  .flag_writer 0x08000200 :
  {
    KEEP(*(.flag_writer))
    . = 0x100;
  } >FLASH =0xFF

  .boot_flash 0x08000300 :
  {
    KEEP(*(.boot_flash))
    . = 0x300;
  } >FLASH =0xFF

  .text 0x08000600 :
  {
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

  /* The flash driver's arm word: first word of RAM, so its address in the
   * pinned driver window never moves. Not zeroed with .bss; loader_main
   * disarms it before anything else. */
  .boot_armed 0x20000000 (NOLOAD) :
  {
    KEEP(*(.bss.boot_armed))
    . = 4;
  } >RAM

  .data :
  {
    . = ALIGN(4);
    _sdata = .;
    *(.data .data.*)
    . = ALIGN(4);
    _edata = .;
  } >RAM AT>FLASH
  _sidata = LOADADDR(.data);
  _boot_image_end = LOADADDR(.data) + SIZEOF(.data);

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

ASSERT(ADDR(.boot_vectors) == 0x08000000 && SIZEOF(.boot_vectors) == 0x40, "loader vectors at 0x08000000, 16 entries")
ASSERT(ADDR(.boot_s0) == 0x08000040 && ADDR(.boot_s0) + SIZEOF(.boot_s0) <= 0x080001C0,
       "the self-check must fit between the vectors and the header")
ASSERT(ADDR(.boot_header) == 0x080001C0 && SIZEOF(.boot_header) == 0x40, "loader header at 0x080001C0, 64 bytes")
ASSERT(ADDR(.flag_writer) == 0x08000200 && SIZEOF(.flag_writer) == 0x100,
       "the flag writer must fill exactly the window 0x08000200-0x080002FF")
ASSERT(ADDR(.boot_flash) == 0x08000300 && SIZEOF(.boot_flash) == 0x300, "flash driver window 0x08000300-0x080005FF")
ASSERT(ADDR(.boot_armed) == 0x20000000 && SIZEOF(.boot_armed) == 4, "the driver's arm word must be the first word of RAM")
ASSERT(_boot_image_end <= 0x08006000, "the unified bootloader runs past 0x08006000 (stock's start)")
