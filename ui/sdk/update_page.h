/* SPDX-License-Identifier: MIT */
/* The updater's pictures (update_page.c). */
#pragma once

#include <stddef.h>
#include <stdint.h>

struct upd89;
struct updater_request;

/* The request for U with its pictures, and room for RUNS runs at its end: in RAM, which has
 * UPDATER_RAM_RESERVE bytes, or allocated. DONE is the string that says it is over. NULL without the
 * memory; *capacity gets the whole size. */
struct updater_request *ui_update_request(const struct upd89 *u, const char *done, uint32_t file_size,
        uint32_t runs, size_t *capacity, void *ram);
