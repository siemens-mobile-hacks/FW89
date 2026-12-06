/* SPDX-License-Identifier: MIT */
/* Files (fw89/fs.h) on lib/safefile and lib/path. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <path/path.h>
#include <safefile/safefile.h>

#include <fw89/fs.h>

#include "sdk_port.h"

struct fw89_file_update {
	struct safefile f;
	char path[SAFEFILE_PATH_MAX];
};

int fw89_fs_app_path(const char *app_id, const char *name, char *buf, size_t len) {
	if (!app_id || !*app_id || !name || !*name || strchr(app_id, '/') || strchr(name, '/'))
		return -EINVAL;
	if (strlen(app_id) + 1 + strlen(name) > FW89_NAME_MAX_DATA)
		return -ENAMETOOLONG;
	const char *dir = sdk_port_apps_dir();
	int n = snprintf(buf, len, "%s/%s.%s", dir, app_id, name);
	if (n < 0 || (size_t)n >= len)
		return -ENAMETOOLONG;
	if (mkdir(dir, 0755) < 0 && errno != EEXIST)
		return -errno;
	return 0;
}

int fw89_fs_replace(const char *path, const void *data, size_t len) {
	return safefile_replace(path, data, len);
}

fw89_file_update *fw89_fs_begin(const char *path) {
	if (!path || strlen(path) >= SAFEFILE_PATH_MAX - 4) {
		errno = ENAMETOOLONG;
		return NULL;
	}
	fw89_file_update *u = malloc(sizeof(*u));
	if (!u) {
		errno = ENOMEM;
		return NULL;
	}
	snprintf(u->path, sizeof(u->path), "%s", path);
	int err = safefile_begin(&u->f, u->path);
	if (err < 0) {
		free(u);
		errno = -err;
		return NULL;
	}
	return u;
}

int fw89_fs_write(fw89_file_update *u, const void *data, size_t len) {
	return safefile_write(&u->f, data, len);
}

int fw89_fs_commit(fw89_file_update *u) {
	int err = safefile_commit(&u->f);
	free(u);
	return err;
}

void fw89_fs_abort(fw89_file_update *u) {
	if (u->f.fd >= 0)
		safefile_abort(&u->f);
	free(u);
}

static bool never(const char *tmp, void *ctx) {
	(void)tmp;
	(void)ctx;
	return false;
}

int fw89_fs_open(const char *path, bool (*valid)(const char *tmp, void *ctx), void *ctx) {
	return safefile_open(path, valid ? valid : never, ctx);
}

int fw89_path_join(char *dst, size_t cap, const char *base, const char *rel) {
	return path_join(dst, cap, base, rel);
}

const char *fw89_path_name(const char *path) {
	return path_basename(path);
}

size_t fw89_path_parent_len(const char *path) {
	return path_dirname_len(path);
}

const char *fw89_path_ext(const char *path) {
	return path_extension(path);
}

bool fw89_path_within(const char *path, const char *dir) {
	return path_is_within(path, dir);
}
