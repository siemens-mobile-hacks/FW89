/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <platform/sgold_storage.h>

/* D125, shared by fw89_data.c and fw89_sgold_storage.c (fw89_storage_cut.c): after a sieffs
 * mount of device at point, made with options and writable unless the caller made it read-only,
 * notes the drive of so many blocks when its last format was cut (sieffs mounted it empty and
 * read-only), or when it is blank: it was found erased and never had one. The strings must outlive
 * the boot. */
void storage_cut_check(const char *device, const char *point, const char *options, bool writable,
        unsigned blocks, bool blank);

/* A block is erased, or found blank: one more done while fw89_storage_format_cut() runs. */
void storage_cut_block(uint32_t started_ms, bool erased);
