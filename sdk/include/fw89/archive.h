/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Since 0.36. Call on a worker thread. With dest NULL, visit is called for each
 * relative path (size -1 unknown, -2 directory). Return nonzero to stop.
 * Otherwise extract entry index (zero-based, -1 for all) into a new directory.
 * A selected directory includes its descendants.
 * Never replaces existing files. On failure completed entries may remain.
 * cancel is optional. Returns zero, visit's error, or a negative errno. */
typedef int (*fw89_archive_visit)(void *ctx, const char *name, int64_t size);
typedef bool (*fw89_archive_cancel)(void *ctx);
int fw89_archive_read(const char *path, const char *dest, int index, fw89_archive_visit visit,
        fw89_archive_cancel cancel, void *ctx);

/* Create path.zip from one file or directory tree. Fails if path.zip exists. */
int fw89_archive_zip(const char *path, fw89_archive_cancel cancel, void *ctx);
