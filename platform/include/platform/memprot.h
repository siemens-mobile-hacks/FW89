/* SPDX-License-Identifier: MIT */
/*
 * Page protection of RAM (D111): code read-only once placed, guard pages under program stacks.
 * Implemented by the chip port's MMU code (os/nuttx/arch/pmb887x/pmb887x_mmu.c) on the ARM926's
 * 4 KiB small pages: a 1 MiB section of SDRAM is split into a coarse table the first time one of
 * its pages changes, and goes back to a section when all of them are read-write again.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define MEMPROT_PAGE 4096u

enum memprot {
	MEMPROT_RW,   /* read, write, execute */
	MEMPROT_RO,   /* read and execute; a store faults */
	MEMPROT_NONE, /* every access faults (a guard page) */
};

/* Sets the access of the pages of [addr, addr + size), page aligned, in SDRAM or the internal
 * SRAM. 0, -EINVAL for a range outside them or not page aligned, -ENOMEM when no page table is
 * left (nothing changed then). */
int memprot_set(void *addr, size_t size, enum memprot prot);

/* Makes code just written to [addr, addr + size) fetchable: cleans the D-cache over the range
 * and invalidates the I-cache. */
void memprot_sync_code(const void *addr, size_t size);

/* The windows installed packages' variables and hot code live at (D111): virtual addresses
 * below the flash, within BL reach of the core, that nothing else maps. */
#define MEMPROT_WINDOW_START 0x9F000000u
#define MEMPROT_WINDOW_END   0xA0000000u

/* Maps [va, va + size) of a window to the pages at PA (SDRAM, cached; or flash, read-only),
 * page aligned. PA's own mapping stays: the caller doesn't touch the pages through it until
 * memprot_unmap (the D-cache is virtually indexed). Cleans PA's lines first. 0, -EINVAL, or
 * -ENOMEM when no page table is left (nothing changed then). */
int memprot_map(uint32_t va, uint32_t pa, size_t size, enum memprot prot);
/* Unmaps [va, va + size) of a window: writes back and drops its cache lines first. */
void memprot_unmap(uint32_t va, size_t size);

/* The installer's flash block (D111): [addr, addr + size) of the code banks (read-only,
 * cached) becomes writable and uncached for the NOR driver's commands and status reads, until
 * memprot_flash_close maps it back and drops its cache lines (D and I). 0, -EINVAL, -ENOMEM. */
int memprot_flash_open(uint32_t addr, size_t size);
void memprot_flash_close(uint32_t addr, size_t size);
/* The apps area where the image maps a data bank (D114, D154): [addr, addr + size) of flash mapped
 * uncached and writable becomes read-only and cached, a code bank that memprot_flash_open/close
 * serve. For the storage, once it knows that the area is the apps area's and not a disk's. 0,
 * -EINVAL, -ENOMEM. */
int memprot_flash_cache(uint32_t addr, size_t size);
/* Back again, for the end of such a range that becomes a disk's: nothing may run there. */
int memprot_flash_uncache(uint32_t addr, size_t size);

/* [addr, addr + size) of the code banks becomes a data bank, uncached and writable, for good: the
 * stock's volumes, which an SGOLD RAM boot finds at run time. 0, -EINVAL, -ENOMEM. */
int memprot_flash_data(uint32_t addr, size_t size);

/* Whether ADDR is in a page memprot_set made MEMPROT_NONE (for the abort handler). */
int memprot_is_guard(const void *addr);

/* Protects what the image itself placed (at start-up, once): code copied to SDRAM (.sdram_text,
 * or a RAM boot's code), the vector page and the page tables. */
void memprot_lock_image(void);
