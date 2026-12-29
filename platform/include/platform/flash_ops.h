/* SPDX-License-Identifier: MIT */
/*
 * Between the NOR driver and the code that writes a phone's data region, flashmap.c or on SGOLD the
 * storage (fw89_sgold_storage.c): the program or erase that reads may go beside (doc/storage.md),
 * what was done (flashmap_get_stats()) and the write-refusal test. The erase owner holds the bus
 * lock while flash_program_beside() reserves a single nested writer.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <hal/cfi.h>
#include <platform/flashmap.h>

/* A new start of the driver: a suspend may be tried again. */
void flash_ops_init(void);
/* Programs part of an unlocked block while admitting readers between polls. */
int flash_program_range(const struct hal_cfi_chip *c, uint32_t addr, const void *src, size_t len);
/* A short write to another block during an erase. False means take the usual
 * lock. On true, *err is final and the caller must not repeat the write. */
bool flash_program_beside(const struct hal_cfi_chip *c, uint32_t addr, const void *src, size_t len,
        uint32_t logical_block, const volatile bool *frozen, int *err);
/* Erases the unlocked block [start, start + size): 0 or HAL_CFI_ERR_*. */
int flash_erase_block(const struct hal_cfi_chip *c, uint32_t start, uint32_t size);
/* As flashmap_read_beside(), from a flash address. */
bool flash_read_beside(uint32_t addr, void *buf, size_t len);
/* One operation on [addr, addr + len), begun at SINCE (hal_time_us()). */
void flash_count(uint32_t addr, uint32_t len, uint64_t since);
/* Tries to program LEN (2 or 4) bytes of FF at ADDR if that isn't writable, and appends the driver's
 * answer to the N in OUT: the new N. */
unsigned flash_refusal(const struct hal_cfi_chip *c, struct flashmap_refusal *out, unsigned n,
        unsigned max, uint32_t addr, uint32_t len);
