/*
 * Memory map of the chained loader, position B (research/BOOTLOADER-PLAN.md
 * section 5). One header for the loader, the host tests and, through
 * tools, the packer and the emulator gates.
 *
 *   0x08000000-0x08005FFF  vendor bootloader, never written (SAFETY 20)
 *   0x08006000-0x0800AFFF  this loader (20 KB); its first sector holds the
 *                          vectors, the self-check, the header, the pinned
 *                          flag writer and the pinned flash driver
 *   0x0800B000-0x08020FFF  slot A: the application that runs (88 KB)
 *   0x08021000-0x08036FFF  slot B: staging for a download (88 KB)
 *   0x08037000-0x08037FFF  the install journal, two 2 KB sectors (L2, journal.h)
 *   0x08038000-0x0803FFFF  never written by the loader: unused by stock,
 *                          then the settings and the vendor's update flag
 *
 * The loader was planned at 16 KB; the BL0 size measurement (2026-12-16)
 * gave 15.9 KB for L1 without the panel, so the region is 20 KB and each
 * slot 88 KB (plan BD5 said 90 KB).
 *
 * The loader writes only inside [BOOT_WRITE_LO, BOOT_WRITE_HI): inside the
 * range the vendor bootloader erases at every upload, so a vendor-path
 * install resets all loader state (plan section 5).
 */
#ifndef BOOT_LAYOUT_H
#define BOOT_LAYOUT_H

#define BOOT_FLASH_BASE 0x08000000u
#define BOOT_SECTOR_SIZE 0x800u

#ifdef BOOT_UNIFIED
/* The unified bootloader at 0x08000000 (research/UNIFIED-BOOTLOADER-DESIGN.md
 * section 1): it replaces the vendor bootloader; slot A is at stock's
 * address, so stock 1.06 runs there unchanged. */
#define BOOT_LOADER_BASE 0x08000000u
#define BOOT_LOADER_SIZE 0x6000u
#define BOOT_SLOT_A 0x08006000u
#define BOOT_SLOT_B 0x0801E800u
#define BOOT_SLOT_SIZE 0x18800u /* 49 sectors, 98 KB */
#else
#define BOOT_LOADER_BASE 0x08006000u
#define BOOT_LOADER_SIZE 0x5000u

#define BOOT_SLOT_A 0x0800B000u
#define BOOT_SLOT_B 0x08021000u
#define BOOT_SLOT_SIZE 0x16000u /* 44 sectors, 88 KB */
#endif

#define BOOT_JOURNAL 0x08037000u
#define BOOT_JOURNAL_SIZE 0x1000u

/* Flash the loader may erase or program: both slots and the journal. */
#define BOOT_WRITE_LO BOOT_SLOT_A
#define BOOT_WRITE_HI 0x08038000u

/* RAM: 96 KB; the top 16 bytes are the request cell (boot_cell.h), kept
 * out of every image's RAM region by its linker script. */
#define BOOT_RAM_BASE 0x20000000u
#define BOOT_RAM_END 0x20017FF0u

/* The image header sits after the vector table (97 entries = 0x184 bytes
 * for an application, 16 for the loader). */
#define BOOT_HEADER_OFFSET 0x1C0u

/* The loader's own version, in its header and in its reply to iMap's
 * version query: non-zero and distinct from every application. 0.901 was
 * L1 (BL5, 2026-12-17); 0.902 adds the journal, the swap and the trial. */
#ifdef BOOT_UNIFIED
/* The unified bootloader: 0.950 in its header and IDENTIFY. In update mode
 * it answers iMap's version query with 0.00, as the vendor's (design 5.2). */
#define BOOT_LOADER_VERSION {0x00, 0x09, 0x05, 0x00}
#else
#define BOOT_LOADER_VERSION {0x00, 0x09, 0x00, 0x02}
#endif

#endif
