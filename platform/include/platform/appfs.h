/* SPDX-License-Identifier: MIT */
/*
 * /app (D111): the installed packages as a read-only file system. The board mounts it (type
 * "fw89app") and asks the store, which registers these calls once it has mounted the apps area:
 *   /app/bin/<name>.elf            console programs and UI apps, rebuilt from their records
 *   /app/lib/<name>.so             libraries
 *   /app/packages/<bundle>.pkg89   every installed package: its modules and files
 *   /app/share/<bundle>/<file>     a bundle's files, read in place from the flash
 * A module or .pkg89 installs the same thing again (appstore_elf_open, appstore_pkg_open): its
 * bytes are made as they are read, by READ.
 * Before that, and without an apps area (a RAM boot), /app has its four directories, empty.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define APPFS_NAME_MAX 47

struct appfs_entry {
	char name[APPFS_NAME_MAX + 1];
	bool dir;
	uint32_t size;
	const uint8_t *data; /* a file's bytes, valid while the store is held; NULL: made by READ */
};

struct appfs_ops {
	/* Entry INDEX of directory DIR ("share/<bundle>" or "bin", "lib", "packages", "share"): 0,
	 * or -ENOENT past its end or for no such directory. */
	int (*list)(const char *dir, unsigned index, struct appfs_entry *out);
	/* The file at PATH ("bin/x.elf", "packages/b.pkg89", "share/b/f"): 0 or -ENOENT. */
	int (*lookup)(const char *path, struct appfs_entry *out);
	/* Holds the store: nothing moves meanwhile. ON: false, at once, while an install or
	 * uninstall keeps it (the caller fails with EBUSY and doesn't release it). */
	bool (*hold)(bool on);
	/* LEN bytes from OFF of a made file (data NULL), the store not held: the count, 0 at its
	 * end, or -errno (EIO when the file was moved or changed since the first read, and from then
	 * on). *STATE starts NULL; RELEASE frees it. */
	int (*read)(const char *path, void **state, uint32_t off, void *buf, uint32_t len);
	void (*release)(void *state);
	/* The apps area's bytes, and those free (statfs). */
	void (*space)(uint32_t *total, uint32_t *avail);
};

void appfs_register(const struct appfs_ops *ops);
