/* SPDX-License-Identifier: MIT */
/* The calling app's own files (fw89_app_get_path, fw89_app_get_large_path): whose code calls. */
#include <errno.h>

#include <fw89/fs.h>
#include <fw89/system/fs.h>

#include "module.h"

static bool caller(const void *ret, char id[MODULE_ID_SIZE], char *buf, size_t len) {
	if (module_id_at((uintptr_t)ret, id))
		return true;
	if (buf && len)
		buf[0] = 0;
	return false;
}

__attribute__((noinline)) int fw89_app_resolve_path(const char *name, char *buf, size_t len) {
	char id[MODULE_ID_SIZE];
	return caller(__builtin_return_address(0), id, buf, len) ? fw89_app_path_of(id, name, buf, len)
	                                                         : -ENOTSUP;
}

__attribute__((noinline)) int fw89_app_resolve_large_path(const char *name, char *buf, size_t len) {
	char id[MODULE_ID_SIZE];
	return caller(__builtin_return_address(0), id, buf, len)
	               ? fw89_app_large_path_of(id, name, buf, len)
	               : -ENOTSUP;
}
