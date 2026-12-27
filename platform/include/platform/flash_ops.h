/* SPDX-License-Identifier: MIT */
/*
 * Between the NOR driver and the code that writes a phone's data region, flashmap.c or on SGOLD the
 * storage (fw89_sgold_storage.c): the erase that reads may go beside (doc/storage.md, "Reading while
 * a block is erased"), what was done (flashmap_get_stats()) and the write-refusal test. The caller
 * keeps other programs and erases out.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <hal/cfi.h>
#include <platform/flashmap.h>

/* A new start of the driver: a suspend may be tried again. */
void flash_ops_init(void);
/* Erases the unlocked block [start, start + size): 0 or HAL_CFI_ERR_*. */
int flash_erase_block(const struct hal_cfi_chip *c, uint32_t start, uint32_t size);
/* As flashmap_read_beside_erase(), from a flash address. */
bool flash_read_beside(uint32_t addr, void *buf, size_t len);
/* One operation on [addr, addr + len), begun at SINCE (hal_time_us()). */
void flash_count(uint32_t addr, uint32_t len, uint64_t since);
/* Tries to program LEN (2 or 4) bytes of FF at ADDR if that isn't writable, and appends the driver's
 * answer to the N in OUT: the new N. */
unsigned flash_refusal(const struct hal_cfi_chip *c, struct flashmap_refusal *out, unsigned n,
        unsigned max, uint32_t addr, uint32_t len);
