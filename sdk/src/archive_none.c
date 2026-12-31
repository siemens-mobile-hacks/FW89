/* SPDX-License-Identifier: MIT */
/*
 * fw89/archive.h in an image whose archives app is a package (D131): the package carries the
 * readers (src/archive.c and libarchive), the image answers -ENOSYS.
 */
#include <errno.h>

#include <fw89/system/archive.h>

int fw89_archive_read(const char *path, const char *dest, int index, fw89_archive_visit visit,
        fw89_archive_cancel cancel, void *ctx) {
	(void)path, (void)dest, (void)index, (void)visit, (void)cancel, (void)ctx;
	return -ENOSYS;
}

int fw89_archive_zip(const char *path, fw89_archive_cancel cancel, void *ctx) {
	(void)path, (void)cancel, (void)ctx;
	return -ENOSYS;
}

#include "archive_api.h"
