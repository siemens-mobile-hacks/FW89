/* SPDX-License-Identifier: MIT */
#include <fw89/system/archive.h>
#include "reader.h"

int fw89_archive_read(const char *path, const char *dest, int index, fw89_archive_visit visit,
        fw89_archive_cancel cancel, void *ctx) {
	return archive_process(path, dest, index, visit, cancel, ctx);
}

int fw89_archive_zip(const char *path, fw89_archive_cancel cancel, void *ctx) {
	return archive_pack(path, cancel, ctx);
}

#include "archive_api.h"
