/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

#include <platform/sgold_storage.h>

/* D125, shared by fw89_data.c and fw89_sgold_storage.c (fw89_storage_cut.c): after a sieffs
 * mount of device at point, made with options and writable unless the caller made it read-only,
 * notes the drive when its last format was cut (sieffs mounted it empty and read-only). The
 * strings must outlive the boot. */
void storage_cut_check(const char *device, const char *point, const char *options, bool writable);
