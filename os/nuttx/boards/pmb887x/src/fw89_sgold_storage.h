/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

/* Storage initialization for full SGOLD boots. Cable boots use volatile drives. */
int fw89_sgold_storage(void);

/* The stock volume map fw89_sgold_storage() found and mounted (also under FW89's own disk), or NULL. */
struct fw89_sgold_map;
const struct fw89_sgold_map *fw89_sgold_stock_map(void);

/* The chip the stock volumes' driver probed (NULL before, or when the probe failed). */
struct hal_cfi_chip;
const struct hal_cfi_chip *fw89_sgold_chip(void);

/* Holds (true) or releases the stock volumes' bus lock: flash programs and erases outside the
 * volumes (the apps installer) run under it, never alongside the volumes' own writes. */
void fw89_sgold_hold(bool on);
/* Flash images: keeps every stock-volume access out while on (the crash log's erase, exitflash). */
void fw89_sgold_storage_hold(bool on);
