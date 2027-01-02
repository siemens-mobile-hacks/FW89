/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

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

/* How the flash may be divided between the apps area and FW89's own disk (D154). */
struct fw89_storage_split {
	uint32_t border; /* the disk's part that can shrink starts here; the apps area ends at it */
	uint32_t apps, disk; /* bytes */
	bool current;        /* the phone has it now, with FW89's own disk */
	bool preset;         /* what to propose: the current one, else the board's own */
};
#define FW89_STORAGE_SPLITS 16
/* Those this phone's flash allows, the smallest apps area first: how many, 0 if it can't be
 * erased. What is installed isn't looked at: sdk_store_evacuate() packs it below the border. */
unsigned fw89_storage_splits(struct fw89_storage_split *out, unsigned max);

/* Destructive: one empty disk from BORDER on, one of fw89_storage_splits(), or 0 for as it is.
 * Call only after explicit confirmation with user services quiesced, and with nothing installed
 * past BORDER: the disk takes that flash. Returns -EBUSY or -EINVAL without erasing if a volume is
 * still in use or BORDER isn't one. Restart after success, or on an I/O error after the erase has
 * begun. */
int fw89_storage_reset(uint32_t border);

/* FW89's own disk only (FW89_STORAGE_POOLED): the same border without losing a file (D155).
 * fw89_storage_pack() reclaims blocks of the mounted /data until what is on it fits a disk from
 * BORDER on: 0, -ENOSPC when it can't, or another negative errno; every file stays either way.
 * fw89_storage_resize() then moves the border, on the conditions of fw89_storage_reset(). -EBUSY,
 * -EINVAL and -ENOSPC: nothing changed. Restart after success, or on any other error: a cut or a
 * failure leaves the files, and the next start finishes what is left. */
int fw89_storage_pack(uint32_t border);
int fw89_storage_resize(uint32_t border);

enum fw89_storage_phase {
	FW89_STORAGE_PHASE_IDLE,
	FW89_STORAGE_PHASE_ERASE,
	FW89_STORAGE_PHASE_MOVE, /* fw89_storage_resize()'s blocks */
	FW89_STORAGE_PHASE_FORMAT,
	FW89_STORAGE_PHASE_CHECK
};

/* The progress of a reset, a resize or fw89_storage_format_cut(), safe from any thread: blocks done of the total, updated per
 * block; done == total from the format on. IDLE until a first erase; after a reset its last phase
 * stays until the next begins erasing. */
void fw89_storage_progress(unsigned *done, unsigned *total, enum fw89_storage_phase *phase);

/* Debug console only (fw89 erase-delay): sleep ms after each block erased, so a format's
 * progress can be watched. */
void fw89_storage_test_delay(unsigned ms);

/* Every image: /data couldn't be opened at start. The phone runs without it; the UI says so. */
bool fw89_storage_failed(void);
/* Every image: /data opened, but its file system or its flash takes no writes. */
bool fw89_storage_readonly(void);

/* D125: a drive (/data, /cache or /config) whose last format a cut of power stopped mounts empty
 * and read-only; the UI asks the user, once a boot, whether to format it. Every image links
 * these (os/nuttx/adapters/hal_os.c: none where nothing mounts so). */
#define FW89_STORAGE_CUT_MAX 3

/* The mount points of the drives in that state, in mount order: how many, at most max. */
unsigned fw89_storage_cut(const char *points[], unsigned max);

/* The drive fw89_storage_cut() names was found erased and has no format yet: nothing on it can be
 * lost. */
bool fw89_storage_first(void);

/* Destructive: only after the user's yes, or when fw89_storage_first(). Formats the drive at point,
 * one fw89_storage_cut() names, and mounts it read-write. -ENOENT when it is not one, -EBUSY when it
 * is in use (nothing written), else what the format returned. */
int fw89_storage_format_cut(const char *point);
