/* SPDX-License-Identifier: MIT */
/* Deleting a Java program (apps.h). POSIX only: test/host/apps/test_java_uninstall.c. */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/system/fop.h>

#include "apps.h"

uint64_t java_data_size(const char *path) {
	char p[FOP_PATH_MAX];
	uint64_t bytes = 0;
	for (unsigned i = 0; java_data_path(path, i, p, sizeof(p)) == 0; i++) {
		struct fop_scan scan;
		if (fop_scan(p, &scan) == 0)
			bytes += scan.bytes;
	}
	return bytes;
}

static bool folder_empty(const char *path) {
	DIR *d = opendir(path);
	struct dirent *e;
	bool empty = d != NULL;
	while (empty && (e = readdir(d)) != NULL)
		empty = !strcmp(e->d_name, ".") || !strcmp(e->d_name, "..");
	if (d)
		closedir(d);
	return empty;
}

int java_delete(const struct java_jar *jar, bool keep_data, bool *gone) {
	char path[FOP_PATH_MAX], folder[FW89_JAVA_PATH_MAX + 1];
	struct stat st;
	int err = 0;
	*gone = false;
	snprintf(folder, sizeof(folder), "%s", jar->path);
	*strrchr(folder, '/') = 0;
	if (unlink(jar->path) != 0) {
		if (errno != ENOENT)
			return -errno;
		/* Deleted before now, or its card is out. */
		if (stat(folder, &st) != 0)
			return -ENODEV;
	}
	*gone = true;
	jar_jad(jar->path, path, sizeof(path));
	if (unlink(path) != 0 && errno != ENOENT)
		err = -errno;
	for (unsigned i = 0; !keep_data && java_data_path(jar->path, i, path, sizeof(path)) == 0; i++) {
		int e = fop_remove_tree(path);
		if (e && e != -ENOENT && !err)
			err = e;
	}
	if (jar->folder && folder_empty(folder) && rmdir(folder) != 0 && !err)
		err = -errno;
	return err;
}
