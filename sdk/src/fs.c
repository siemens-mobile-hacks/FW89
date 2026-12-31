/* SPDX-License-Identifier: MIT */
/* Files (fw89/fs.h) on lib/safefile and lib/path. */
#include <fw89/system/fs.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <strings.h>
#include <unistd.h>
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
	char ready[SAFEFILE_PATH_MAX];
	struct fw89_file_update *next;
};

static pthread_mutex_t updates_lock = PTHREAD_MUTEX_INITIALIZER;
static fw89_file_update *updates;

static bool suffix(const char *path, const char *ending) {
	size_t n = strlen(path), m = strlen(ending);
	return n >= m && !strcasecmp(path + n - m, ending);
}

/* .~fw.tmp can be partial. Only a synced .~fw can replace the destination. */
static int reserve(const char *path, fw89_file_update **out) {
	if (!out)
		return -EINVAL;
	*out = NULL;
	if (!path || !*path || suffix(path, ".~fw") || suffix(path, ".~fw.tmp"))
		return -EINVAL;
	fw89_file_update *u = calloc(1, sizeof(*u));
	if (!u)
		return -ENOMEM;
	int err = path_join(u->path, sizeof(u->path), "", path);
	if (!err && (suffix(u->path, ".~fw") || suffix(u->path, ".~fw.tmp")))
		err = -EINVAL;
	if (!err && strlen(u->path) + sizeof(".~fw.tmp") > sizeof(u->ready))
		err = -ENAMETOOLONG;
	if (err) {
		free(u);
		return err;
	}
	strcpy(u->ready, u->path);
	strcat(u->ready, ".~fw");
	pthread_mutex_lock(&updates_lock);
	for (fw89_file_update *other = updates; other; other = other->next)
		if (!strcasecmp(other->path, u->path)) {
			pthread_mutex_unlock(&updates_lock);
			free(u);
			return -EBUSY;
		}
	u->next = updates;
	updates = u;
	pthread_mutex_unlock(&updates_lock);
	*out = u;
	return 0;
}

static void release_update(fw89_file_update *u) {
	pthread_mutex_lock(&updates_lock);
	fw89_file_update **p = &updates;
	while (*p != u)
		p = &(*p)->next;
	*p = u->next;
	pthread_mutex_unlock(&updates_lock);
	free(u);
}

static int recover(fw89_file_update *u) {
	struct stat st;
	if (stat(u->ready, &st))
		return errno == ENOENT ? 0 : -errno;
	if (!S_ISREG(st.st_mode))
		return -EINVAL;
	if (stat(u->path, &st) == 0)
		return unlink(u->ready) ? -errno : 0;
	if (errno != ENOENT)
		return -errno;
	return rename(u->ready, u->path) ? -errno : 0;
}

int fw89_app_get_file_path(const char *app_id, const char *name, char *buf, size_t len) {
	if (!app_id || !*app_id || !name || !*name || !buf || strpbrk(name, "/\\") ||
	        !strcmp(name, ".") || !strcmp(name, "..") || !strcmp(app_id, ".") ||
	        !strcmp(app_id, "..") || strspn(app_id, "abcdefghijklmnopqrstuvwxyz"
	                "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != strlen(app_id))
		return -EINVAL;
	if (fw89_file_name_utf16_units(app_id) + 1 + fw89_file_name_utf16_units(name) >
	        FW89_FILE_NAME_MAX_UTF16_UNITS)
		return -ENAMETOOLONG;
	const char *dir = sdk_port_apps_dir();
	int n = snprintf(buf, len, "%s/%s.%s", dir, app_id, name);
	if (n < 0 || (size_t)n >= len) {
		if (len)
			buf[0] = 0;
		return -ENAMETOOLONG;
	}
	return safefile_mkdirs(dir);
}

int fw89_file_update_begin(const char *path, fw89_file_update **out) {
	int err = reserve(path, out);
	if (err)
		return err;
	fw89_file_update *u = *out;
	err = recover(u);
	if (!err)
		err = safefile_begin(&u->f, u->ready);
	if (err) {
		release_update(u);
		*out = NULL;
	}
	return err;
}

int fw89_file_update_write(fw89_file_update *u, const void *data, size_t len) {
	if (!u)
		return -EINVAL;
	if (!data && len)
		return u->f.err = -EINVAL;
	return safefile_write(&u->f, data, len);
}

int fw89_file_update_commit(fw89_file_update *u) {
	if (!u)
		return -EINVAL;
	int err = safefile_commit(&u->f);
	if (!err && unlink(u->path) && errno != ENOENT)
		err = -errno;
	if (!err && rename(u->ready, u->path))
		err = -errno;
	release_update(u);
	return err;
}

void fw89_file_update_cancel(fw89_file_update *u) {
	if (!u)
		return;
	safefile_abort(&u->f);
	release_update(u);
}

int fw89_file_replace(const char *path, const void *data, size_t len) {
	fw89_file_update *u;
	int err = fw89_file_update_begin(path, &u);
	if (err)
		return err;
	err = fw89_file_update_write(u, data, len);
	if (err) {
		fw89_file_update_cancel(u);
		return err;
	}
	return fw89_file_update_commit(u);
}

int fw89_file_open_legacy(const char *path, bool (*valid)(const char *, void *), void *ctx) {
	fw89_file_update *u;
	int result = reserve(path, &u);
	if (result)
		return result;
	result = recover(u);
	if (!result && valid) {
		/* Legacy records own their .tmp sibling and validate it on recovery.
		 * A public reader must leave an unrelated .tmp file alone. */
		result = safefile_open(u->path, valid, ctx);
	} else if (!result) {
		result = open(u->path, O_RDONLY);
		if (result < 0)
			result = -errno;
	}
	release_update(u);
	return result;
}

int fw89_file_open_read(const char *path) {
	return fw89_file_open_legacy(path, NULL, NULL);
}

int fw89_file_read_all(const char *path, void *buffer, size_t capacity) {
	if (capacity && !buffer)
		return -EINVAL;
	int fd = fw89_file_open_read(path);
	if (fd < 0)
		return fd;
	size_t n = 0;
	int err = 0;
	for (;;) {
		unsigned char extra;
		bool full = n == capacity || n == INT_MAX;
		size_t room = capacity - n;
		ssize_t r = read(fd, full ? &extra : (unsigned char *)buffer + n,
		        full ? 1 : room < 4096 ? room : 4096);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0) {
			if (r < 0)
				err = -errno;
			break;
		}
		if (full || n + (size_t)r > INT_MAX) {
			err = n == capacity ? -EFBIG : -EOVERFLOW;
			break;
		}
		n += (size_t)r;
	}
	if (close(fd) && !err)
		err = -errno;
	return err ? err : (int)n;
}

int fw89_path_join(const char *base, const char *rel, char *dst, size_t cap) {
	return path_join(dst, cap, base, rel);
}

const char *fw89_path_file_name(const char *path) {
	return path_basename(path);
}

size_t fw89_path_parent_length(const char *path) {
	return path_dirname_len(path);
}

const char *fw89_path_extension(const char *path) {
	return path_extension(path);
}

bool fw89_path_is_within(const char *path, const char *dir) {
	return path_is_within(path, dir);
}

/* The storage mount owns the attributes. Use chmod only on a regular
 * file whose mount exposes write protection through its mode. */
#include <fw89/system/attributes.h>
#ifdef __NuttX__
int os_card_attributes(const char *path, unsigned set, unsigned clear);
#endif
int fw89_attributes(const char *path, unsigned *mask) {
	if (!mask || !path || *path != '/' || strstr(path, "/../") || strstr(path, "//") ||
	        (strlen(path) >= 3 && !strcmp(path + strlen(path) - 3, "/..")))
		return -EINVAL;
	*mask = 0;
	struct stat st;
	if (lstat(path, &st))
		return -errno;
	if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode))
		return -EINVAL;
	if (fw89_path_is_within(path, "/app"))
		return -EROFS;
#ifdef __NuttX__
	if (fw89_path_is_within(path, FW89_FOLDER_CARD)) {
		int value = os_card_attributes(path, 0, 0);
		if (value >= 0)
			*mask = FW89_ATTR_READONLY | FW89_ATTR_HIDDEN | FW89_ATTR_SYSTEM | FW89_ATTR_ARCHIVE;
		return value;
	}
#endif
	if (S_ISREG(st.st_mode))
		*mask = FW89_ATTR_READONLY;
	return (st.st_mode & S_IWUSR) ? 0 : FW89_ATTR_READONLY;
}
int fw89_attributes_change(const char *path, unsigned set, unsigned clear) {
	unsigned mask;
	int before = fw89_attributes(path, &mask);
	if (before < 0)
		return before;
	if ((set & clear) || ((set | clear) & ~mask))
		return -ENOTSUP;
#ifdef __NuttX__
	if (fw89_path_is_within(path, FW89_FOLDER_CARD)) {
		int r = os_card_attributes(path, set, clear);
		if (r < 0)
			return r;
	} else
#endif
	        if (set | clear) {
		struct stat st;
		if (lstat(path, &st))
			return -errno;
		if (!S_ISREG(st.st_mode))
			return -EINVAL;
		mode_t mode = st.st_mode & 0777;
		if (chmod(path, set ? mode & ~0222 : mode | 0200))
			return -errno;
	}
	int result = fw89_attributes(path, &mask);
	if (result < 0)
		return result;
	return (unsigned)result == (((unsigned)before & ~clear) | set) ? 0 : -EIO;
}
