/* SPDX-License-Identifier: MIT */
/*
 * Demand paging of a RAM-boot image's paged libraries from fw89.img on the memory card (D89,
 * doc/spikes/S-demand-paging.md), implemented by the chip port (pmb887x_paging.c). A flash image
 * has nothing paged: its state is PAGING_NONE and the calls do nothing.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum paging_state {
	PAGING_NONE,     /* nothing paged (a flash image) */
	PAGING_RESIDENT, /* every page in the loaded payload */
	PAGING_CARD,     /* pages in a pool of frames, read from the card on demand */
};

struct paging_stats {
	uint8_t state;           /* enum paging_state */
	bool card_gone;          /* the card was removed since the switch */
	uint32_t pages;          /* paged pages (4 KiB) */
	uint32_t frames;         /* frames of the pool (0 while resident) */
	uint32_t mapped;         /* pages mapped now */
	uint32_t held;           /* pages in a frame now */
	uint32_t runs;           /* the file's sector runs on the card */
	uint32_t heap_bytes;     /* given to the heap at the switch */
	uint32_t soft;           /* faults served without I/O */
	uint32_t hard;           /* page fills from the card */
	uint32_t evictions;
	uint32_t retries;        /* card reads repeated after an error or a CRC mismatch */
	uint64_t fill_us;        /* time in fills */
	uint32_t fill_max_us;
	uint32_t locked_code;    /* faults from locked code (on paged data) */
	uint32_t last_locked_pc;
	uint32_t irq_off;        /* faults with IRQs off or the scheduler locked (fatal when paging) */
	uint32_t last_irq_off_pc;
};

/*
 * After storaged mounted a card (path: the payload's name on it), or found none (NULL). Resident:
 * switches to paging from path if it is the running payload, else logs why everything stays
 * resident. Paging: checks that path is still the same file. 0 or a negative errno.
 */
int paging_card_attach(const char *path);
/* Before storaged unmounts the card: while paging, every later fill would fail. */
void paging_card_detach(void);
void paging_get_stats(struct paging_stats *stats);
/* Unmaps every page and empties the pool (a test's cold start). */
void paging_drop(void);
