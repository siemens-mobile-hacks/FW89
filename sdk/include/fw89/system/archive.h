/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <fw89/archive.h>

#ifdef __cplusplus
extern "C" {
#endif


/* Since 0.36. Call on a worker thread. With dest NULL, visit is called for each
 * relative path (size -1 unknown, -2 directory). Return nonzero to stop.
 * Otherwise extract entry index (zero-based, -1 for all) into a new directory.
 * Index -2 asks visit before each entry, with size -3. Return 1 to include,
 * 0 to skip or a negative error to stop. The usual progress calls follow.
 * A selected directory includes its descendants. visit, if given, then hears how
 * many bytes of an entry are written, from 0 on (-2 directory), and with size -4 that the entry is
 * damaged: its file is removed, and the others of a ZIP or RAR still follow before -EBADMSG.
 * Never replaces existing files. On failure completed entries may remain; without
 * one, and when cancelled, the new directory goes again.
 * cancel is optional. Returns zero, visit's error, or a negative errno, -ENOTSUP
 * for an entry with a password. */
typedef int (*fw89_archive_visit)(void *ctx, const char *name, int64_t size);
typedef bool (*fw89_archive_cancel)(void *ctx);
int fw89_archive_read(const char *path, const char *dest, int index, fw89_archive_visit visit,
        fw89_archive_cancel cancel, void *ctx);

/* Create path.zip from one file or directory tree. Fails if path.zip exists. Several entries of
 * one directory go into the archive that the first line of path names, the directory (with its
 * "/") on the second line and an entry on each one after it (SDK 0.93).
 * A second line of @0 through @9 selects compression and absolute source
 * paths on the following lines, stored under their base names. */
int fw89_archive_zip(const char *path, fw89_archive_cancel cancel, void *ctx);

#ifdef __cplusplus
}
#endif
