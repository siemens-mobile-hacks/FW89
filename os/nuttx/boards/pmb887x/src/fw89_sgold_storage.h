/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Storage initialization for full SGOLD boots. Cable boots use volatile drives. */
int fw89_sgold_storage(void);

/* The stock volume map fw89_sgold_storage() found and mounted (also under FW89's own disk), or NULL. */
struct fw89_sgold_map;
const struct fw89_sgold_map *fw89_sgold_stock_map(void);

/* The end of the apps area's part in the run it shares with FW89's own disk (D154), and its *START;
 * both the same when it has none there. */
uint32_t fw89_sgold_apps_more(uint32_t *start);

/* The map of a phone an update may write (doc/updates.md): the stock's own table lists it, the flash is
 * one FW89 writes, and the board was recognised; or NULL. */
const struct fw89_sgold_map *fw89_sgold_update_map(void);

/* Where /data lies, {start, end} addresses in its volume's order: how many, 0 when it isn't in the
 * flash. */
unsigned fw89_sgold_data_parts(uint32_t (*parts)[2], unsigned max);

/* The chip the stock volumes' driver probed (NULL before, or when the probe failed). */
struct hal_cfi_chip;
const struct hal_cfi_chip *fw89_sgold_chip(void);

/* Flash images: keeps every stock-volume access out while on (the crash log's erase, exitflash). */
void fw89_sgold_storage_hold(bool on);
