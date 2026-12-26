/* SPDX-License-Identifier: MIT */
/*
 * What a firmware update may write on an SGOLD phone, and where a file of its own disk lies
 * (doc/updates.md "SGOLD"): plain functions over a flash layout (fw89_sgold_maps), shared by FW89,
 * the updater and the host tests.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <platform/updater.h>

/* The board id in the header of the SGOLD image (tools/sgold/full.py), the same on every phone. */
#define UPDATER_SGOLD_IMAGE "s66full"

/* The image's two windows, the same on every layout. */
#define UPDATER_SGOLD_START    0xA0080000u
#define UPDATER_SGOLD_GAP      0xA00A0000u
#define UPDATER_SGOLD_BODY     0xA0840000u
#define UPDATER_SGOLD_BODY_END 0xA0E00000u

/* The windows and the layout's apps area without what a phone's user gave it of the disk (D154), by
 * address, {start, end}, runs that touch joined: how many. An update fits every phone of a layout. */
#define UPDATER_SGOLD_RUNS (2 + FW89_SGOLD_MAP_APPS)
unsigned updater_sgold_runs(const struct fw89_sgold_map *map, uint32_t runs[UPDATER_SGOLD_RUNS][2]);

bool updater_in_runs(const uint32_t (*runs)[2], unsigned n, uint32_t addr, uint32_t size);

/* Fills OUT for a phone with the flash layout MAP. */
void updater_sgold_phone(const struct fw89_sgold_map *map, struct updater_phone *out);

/* RUN[0, *N) hold offsets in a volume whose bytes lie in PARTS, {start, end} addresses in the
 * volume's order: they become addresses, one that crosses from part to part cut in two. False for
 * an offset outside, or more than MAX runs. */
bool updater_place_runs(struct updater_run *run, uint32_t *n, uint32_t max,
        const uint32_t (*parts)[2], unsigned nparts);
