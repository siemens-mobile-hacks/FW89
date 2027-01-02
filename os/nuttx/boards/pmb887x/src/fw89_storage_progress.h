/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <platform/sgold_storage.h>

/* Erase drives' progress and per-block timing, shared by fw89_data.c, fw89_sgold_storage.c and
 * fw89_storage_cut.c (fw89_storage_progress.c). One reset or format at a time. */
uint32_t storage_progress_ms(void);
void storage_progress_begin(unsigned total, unsigned block_kib);
/* A block finished: erased (timed) or found blank and skipped. */
void storage_progress_block(uint32_t started_ms, bool erased);
void storage_progress_phase(enum fw89_storage_phase phase);
/* Logs the timing line once per begin; the last phase stays for the UI's last look. */
void storage_progress_end(int result);
