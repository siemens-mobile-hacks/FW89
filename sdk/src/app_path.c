/* SPDX-License-Identifier: MIT */
/* The calling app's own files (fw89_app_get_path): whose code calls. */
#include <errno.h>

#include <fw89/fs.h>
#include <fw89/system/fs.h>

#include "module.h"

__attribute__((noinline)) int fw89_app_resolve_path(const char *name, char *buf, size_t len) {
	char id[MODULE_ID_SIZE];
	if (!module_id_at((uintptr_t)__builtin_return_address(0), id)) {
		if (buf && len)
			buf[0] = 0;
		return -ENOTSUP;
	}
	return fw89_app_path_of(id, name, buf, len);
}
