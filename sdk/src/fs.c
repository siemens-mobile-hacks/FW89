/* SPDX-License-Identifier: MIT */
/* Files (fw89/fs.h) on lib/safefile and lib/path. */
#include <fw89/system/fs.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <dirent.h>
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

#include "module.h"
#include "sdk_port.h"

#pragma weak module_id_at /* not in images and tests without packages */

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

static int make_folder(const char *path) {
	struct stat st;
	return !stat(path, &st) && S_ISDIR(st.st_mode) ? 0 : safefile_mkdirs(path);
}

/* A full or read-only drive can still be read. */
static bool unwritable(int err) {
	return err == -EROFS || err == -ENOSPC;
}

static bool valid_id(const char *id) {
	return id && *id && strcmp(id, ".") && strcmp(id, "..") &&
	       strspn(id, "abcdefghijklmnopqrstuvwxyz"
	                  "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == strlen(id);
}

/* Each part of NAME, which may end in "/". */
/* On the heap: a thread may have only the default 4 KiB of stack. */
struct work {
	char old[SAFEFILE_PATH_MAX], now[SAFEFILE_PATH_MAX];
};

static int check_name(const char *name, struct work *w) {
	if (strchr(name, '\\'))
		return -EINVAL;
	while (*name) {
		char *part = w->old;
		size_t n = strcspn(name, "/");
		if (!n || (n == 1 && name[0] == '.') || (n == 2 && name[0] == '.' && name[1] == '.'))
			return -EINVAL;
		if (n >= sizeof(w->old))
			return -ENAMETOOLONG;
		memcpy(part, name, n);
		part[n] = 0;
		if (fw89_file_name_utf16_units(part) > FW89_FILE_NAME_MAX_UTF16_UNITS)
			return -ENAMETOOLONG;
		name += n + (name[n] == '/');
	}
	return 0;
}

/*
 * SDK 1.0 kept an app's files as "<apps>/<id>.<name>". PATH has the new form with the "/" after
 * the ID at SLASH: what is there under the old name moves, with what an interrupted replacement
 * left beside it. If it can't, PATH becomes the old one.
 */
static void adopt(char *path, size_t slash, struct work *w) {
	static const char *const left[] = {".~fw", ".tmp"};
	char *old = w->old, *now = w->now;
	struct stat st;
	size_t n = slash + 1 + strcspn(path + slash + 1, "/");
	if (n == slash + 1 || n + sizeof(".~fw") > sizeof(w->old))
		return;
	memcpy(now, path, n);
	now[n] = 0;
	memcpy(old, now, n + 1);
	old[slash] = '.';
	if (!stat(now, &st))
		return;
	bool whole = !stat(old, &st);
	for (unsigned i = 0; i < 2; i++) {
		strcpy(old + n, left[i]);
		strcpy(now + n, left[i]);
		if (stat(old, &st))
			continue;
		if (whole) {
			unlink(old);
			continue;
		}
		now[slash] = 0;
		int err = make_folder(now);
		now[slash] = '/';
		if (err || rename(old, now))
			path[slash] = '.';
	}
	if (!whole)
		return;
	old[n] = now[n] = 0;
	now[slash] = 0;
	int err = make_folder(now);
	now[slash] = '/';
	/* Another thread may have moved it meanwhile. */
	if ((err || rename(old, now)) && stat(now, &st))
		path[slash] = '.';
}

/* Moves all of ID's old files, for apps that list their folder FOLDER. */
static void adopt_all(const char *id, const char *folder, struct work *w) {
	char *old = w->old, *now = w->now;
	size_t n = strlen(id);
	struct stat st;
	bool moved = true;
	/* A directory that changes while it is read may hide an entry: again until none is left. */
	for (unsigned pass = 0; moved && pass < 8; pass++) {
		moved = false;
		DIR *dir = opendir(sdk_port_apps_dir());
		const struct dirent *e;
		while (dir && (e = readdir(dir))) {
			if (strncmp(e->d_name, id, n) || e->d_name[n] != '.' || !e->d_name[n + 1])
				continue;
			int a = snprintf(old, sizeof(w->old), "%s/%s", sdk_port_apps_dir(), e->d_name);
			int b = snprintf(now, sizeof(w->now), "%s/%s", folder, e->d_name + n + 1);
			if (a < (int)sizeof(w->old) && b < (int)sizeof(w->now) && stat(now, &st))
				moved |= !rename(old, now);
		}
		if (dir)
			closedir(dir);
	}
}

/* Whether PATH is a file or a folder with something in it. */
static bool in_use(const char *path) {
	struct stat st;
	bool found = false;
	if (stat(path, &st))
		return false;
	if (!S_ISDIR(st.st_mode))
		return true;
	DIR *d = opendir(path);
	const struct dirent *e;
	while (d && !found && (e = readdir(d)))
		found = strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
	if (d)
		closedir(d);
	return found;
}

/* The card for a large file, unless the first part of NAME is in the phone's memory alone. */
static const char *home_of(const char *id, const char *name, struct work *w) {
	const char *phone = sdk_port_apps_dir(), *card = sdk_port_card_apps_dir();
	int n = (int)strcspn(name, "/");
	if (!card || snprintf(w->now, sizeof(w->now), "%s/%s/%.*s", card, id, n, name) >= (int)sizeof(w->now) ||
	        snprintf(w->old, sizeof(w->old), "%s/%s/%.*s", phone, id, n, name) >= (int)sizeof(w->old))
		return phone;
	if (n && in_use(w->now))
		return card;
	if (n) {
		if (in_use(w->old))
			return phone;
		w->old[strlen(phone) + 1 + strlen(id)] = '.';
		if (in_use(w->old))
			return phone;
	}
	w->now[strlen(card) + 1 + strlen(id)] = 0;
	return sdk_port_card_is_mounted() && !make_folder(w->now) ? card : phone;
}

#define SMALL_MAX 65536

/* SDK 1.1 kept small files on a memory card too: the one for PATH in the phone moves there, unless
   the phone has its own. */
static void take_over(const char *path, const char *id, const char *name, struct work *w) {
	const char *card = sdk_port_card_apps_dir();
	struct stat st;
	if (!card || snprintf(w->now, sizeof(w->now), "%s.~fw", path) >= (int)sizeof(w->now) ||
	        !stat(path, &st) || errno != ENOENT || !stat(w->now, &st) ||
	        snprintf(w->now, sizeof(w->now), "%s/%s/%s", card, id, name) >= (int)sizeof(w->now))
		return;
	int fd = fw89_file_open_read(w->now);
	if (fd < 0)
		return;
	void *data = NULL;
	bool whole = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size <= SMALL_MAX &&
	             (data = malloc(st.st_size + 1)) && read(fd, data, st.st_size + 1) == st.st_size;
	close(fd);
	if (whole && !fw89_file_replace(path, data, st.st_size))
		unlink(w->now);
	free(data);
}

/* PHONE: FW89's own data. OLD_PACKAGE: a package built with SDK 1.0, which may look in the folder of
 * all apps for its old names: they stay until FW89 or a newer version of it has the app's own. */
enum place { PHONE, OLD_PACKAGE, SMALL, SMALL_TO_READ, LARGE };

static int path_with(struct work *w, const char *id, const char *name, char *buf, size_t len,
        enum place place) {
	int err = fw89_file_name_utf16_units(id) > FW89_FILE_NAME_MAX_UTF16_UNITS ? -ENAMETOOLONG
	                                                                          : check_name(name, w);
	if (err)
		return err;
	const char *root = place == LARGE ? home_of(id, name, w) : sdk_port_apps_dir();
	bool make = place != SMALL_TO_READ, on_phone = root == sdk_port_apps_dir();
	size_t slash = strlen(root) + 1 + strlen(id);
	int n = snprintf(buf, len, "%s/%s%s%s", root, id, *name ? "/" : "", name);
	if (n < 0 || (size_t)n >= len || n >= SAFEFILE_PATH_MAX) {
		buf[0] = 0;
		return -ENAMETOOLONG;
	}
	if (place == OLD_PACKAGE) {
		struct stat st;
		buf[slash] = 0;
		bool own = !stat(buf, &st);
		buf[slash] = own ? '/' : '.';
		on_phone = own;
	}
	bool folder = !*name || buf[n - 1] == '/';
	if (buf[n - 1] == '/')
		buf[n - 1] = 0;
	if (make && on_phone) {
		struct stat st;
		char c = buf[slash];
		buf[slash] = 0;
		bool made = stat(buf, &st) && !make_folder(buf);
		if (made || !*name)
			adopt_all(id, buf, w);
		buf[slash] = c;
	}
	if (*name && on_phone)
		adopt(buf, slash, w);
	if (!folder && (place == SMALL || place == SMALL_TO_READ))
		take_over(buf, id, name, w);
	if (!make)
		return 0;
	char *end = folder ? NULL : strrchr(buf, '/');
	if (end)
		*end = 0;
	err = make_folder(buf);
	if (end)
		*end = '/';
	if (!err || unwritable(err))
		return 0;
	buf[0] = 0;
	return err;
}

static int app_path(const char *id, const char *name, char *buf, size_t len,
        enum place place) {
	if (!buf || !len)
		return -EINVAL;
	buf[0] = 0;
	if (!valid_id(id) || !name)
		return -EINVAL;
	struct work *w = malloc(sizeof(*w));
	if (!w)
		return -ENOMEM;
	int err = path_with(w, id, name, buf, len, place);
	free(w);
	return err;
}

int fw89_app_path_of(const char *app_id, const char *name, char *buf, size_t len) {
	return app_path(app_id, name, buf, len, SMALL);
}

int fw89_app_large_path_of(const char *app_id, const char *name, char *buf, size_t len) {
	return app_path(app_id, name, buf, len, LARGE);
}

int fw89_app_path_to_read_of(const char *app_id, const char *name, char *buf, size_t len) {
	return app_path(app_id, name, buf, len, SMALL_TO_READ);
}

__attribute__((noinline)) int fw89_app_get_file_path(const char *app_id, const char *name,
        char *buf, size_t len) {
	char id[MODULE_ID_SIZE];
	if (!name || !*name || strchr(name, '/'))
		return -EINVAL;
	bool package = module_id_at && module_id_at((uintptr_t)__builtin_return_address(0), id);
	return app_path(app_id, name, buf, len, package ? OLD_PACKAGE : PHONE);
}

int fw89_file_update_begin(const char *path, fw89_file_update **out) {
	int err = reserve(path, out);
	if (err)
		return err;
	fw89_file_update *u = *out;
	err = recover(u);
	if (!err)
		err = safefile_begin(&u->f, u->ready);
	const char *card = sdk_port_card_apps_dir();
	if (err == -ENOENT && (path_is_within(u->path, sdk_port_apps_dir()) ||
	                              (card && path_is_within(u->path, card) &&
	                                      sdk_port_card_is_mounted()))) {
		/* fw89_app_get_path could not make the folder: this says why, or makes it now. */
		size_t n = path_dirname_len(u->path);
		char c = u->path[n];
		u->path[n] = 0;
		err = safefile_mkdirs(u->path);
		u->path[n] = c;
		if (!err)
			err = safefile_begin(&u->f, u->ready);
	}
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
	/* The file at path is still whole: nothing would ever read the new one. */
	if (err)
		unlink(u->f.tmp);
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
