/* SPDX-License-Identifier: MIT */
#pragma once

/* Installed S66 only. Cable boots never include the NOR writer. */
enum fw89_storage_state {
	FW89_STORAGE_STOCK,
	FW89_STORAGE_POOLED,
	FW89_STORAGE_MISSING,
	FW89_STORAGE_DAMAGED,
	FW89_STORAGE_IO
};

enum fw89_storage_state fw89_storage_state(void);

/* Destructive. Call only after explicit confirmation with user services
 * quiesced. Returns -EBUSY without erasing if a volume is still in use.
 * Restart after success, or on an I/O error after the erase has begun. */
int fw89_storage_reset(void);
