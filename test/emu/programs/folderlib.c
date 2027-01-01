/* SPDX-License-Identifier: MIT */
/* folders.c's library, which asks for a path itself: the folder is its package's. */
#include <fw89/fs.h>
#include <fw89/package.h>

FW89_LIBRARY("folderlib", "1.0");
FW89_EXPORT(folderlib_path);

int folderlib_path(const char *name, char *buf, size_t len);

int folderlib_path(const char *name, char *buf, size_t len) {
	return fw89_app_get_path(name, buf, len);
}
