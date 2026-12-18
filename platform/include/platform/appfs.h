/* SPDX-License-Identifier: MIT */
/*
 * /app (D111): the installed packages as a read-only file system. The board mounts it (type
 * "fw89app") and asks the store, which registers these calls once it has mounted the apps area:
 *   /app/bin/<name>            console programs and UI apps (the record)
 *   /app/lib/<name>            libraries (the record)
 *   /app/share/<bundle>/<file> a bundle's files, read in place from the flash
 * Before that, and without an apps area (a RAM boot), /app has its three directories, empty.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define APPFS_NAME_MAX 47

struct appfs_entry {
	char name[APPFS_NAME_MAX + 1];
	bool dir;
	uint32_t size;
	const uint8_t *data; /* a file's bytes, valid while the store is held */
};

struct appfs_ops {
	/* Entry INDEX of directory DIR ("share/<bundle>" or "bin", "lib", "share"): 0, or -ENOENT
	 * past its end or for no such directory. */
	int (*list)(const char *dir, unsigned index, struct appfs_entry *out);
	/* The file at PATH ("bin/x", "share/b/f"): 0 or -ENOENT. */
	int (*lookup)(const char *path, struct appfs_entry *out);
	/* Holds the store: nothing moves meanwhile. ON: false, at once, while an install or
	 * uninstall keeps it (the caller fails with EBUSY and doesn't release it). */
	bool (*hold)(bool on);
};

void appfs_register(const struct appfs_ops *ops);
