/* SPDX-License-Identifier: MIT */
/*
 * Page protection of RAM (D111): code read-only once placed, guard pages under program stacks.
 * Implemented by the chip port's MMU code (os/nuttx/arch/pmb887x/pmb887x_mmu.c) on the ARM926's
 * 4 KiB small pages: a 1 MiB section of SDRAM is split into a coarse table the first time one of
 * its pages changes, and goes back to a section when all of them are read-write again.
 */
#pragma once

#include <stddef.h>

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

/* Whether ADDR is in a page memprot_set made MEMPROT_NONE (for the abort handler). */
int memprot_is_guard(const void *addr);

/* Protects what the image itself placed (at start-up, once): code copied to SDRAM (.sdram_text,
 * or a RAM boot's code), the vector page and the page tables. */
void memprot_lock_image(void);
