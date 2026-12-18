/* SPDX-License-Identifier: MIT */
#pragma once

/* Installed images only (the S66: fw89_sgold_storage.c; SGOLD2: fw89_data.c). RAM boots have
 * neither. */
enum fw89_storage_state {
	FW89_STORAGE_STOCK,
	FW89_STORAGE_POOLED,
	FW89_STORAGE_MISSING,
	FW89_STORAGE_DAMAGED,
	FW89_STORAGE_IO,
	/* No stock volume FW89 may use: /data, /cache and /config in RAM, the UI starts. */
	FW89_STORAGE_RAM
};

enum fw89_storage_state fw89_storage_state(void);

#include <stdbool.h>
/* SGOLD only: /data is the S66's disk from before D114's amendment of 2026-12-18, which holds the
 * apps area's range: read-write, no apps area until Erase drives makes the new disk. */
bool fw89_storage_old_disk(void);

/* Destructive. Call only after explicit confirmation with user services
 * quiesced. Returns -EBUSY without erasing if a volume is still in use.
 * Restart after success, or on an I/O error after the erase has begun. */
int fw89_storage_reset(void);

enum fw89_storage_phase {
	FW89_STORAGE_PHASE_IDLE,
	FW89_STORAGE_PHASE_ERASE,
	FW89_STORAGE_PHASE_FORMAT,
	FW89_STORAGE_PHASE_CHECK
};

/* fw89_storage_reset()'s progress, safe from any thread: blocks erased of the total, updated per
 * block; done == total from the format on. IDLE until a first erase; after a reset its last phase
 * stays until the next begins erasing. */
void fw89_storage_progress(unsigned *done, unsigned *total, enum fw89_storage_phase *phase);

/* Debug console only (fw89 erase-delay): sleep ms after each block erased, so the emulator's
 * instant erase (doc/emu-gaps/2026-12-06-cfi-flash-instant-operations.md) can be watched. */
void fw89_storage_test_delay(unsigned ms);

/* D125: a drive (/data, /cache or /config) whose last format a cut of power stopped mounts empty
 * and read-only; the UI asks the user, once a boot, whether to format it. Every image links
 * these (os/nuttx/adapters/hal_os.c: none where nothing mounts so). */
#define FW89_STORAGE_CUT_MAX 3

/* The mount points of the drives in that state, in mount order: how many, at most max. */
unsigned fw89_storage_cut(const char *points[], unsigned max);

/* Destructive: only after the user's yes. Finishes the format of the drive at point, one
 * fw89_storage_cut() names, and mounts it read-write. -ENOENT when it is not one, -EBUSY when it
 * is in use (nothing written), else what the format returned. */
int fw89_storage_format_cut(const char *point);
