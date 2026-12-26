/* SPDX-License-Identifier: MIT */
/*
 * What a MIDlet may open (doc/java-siemens-api.md "Files"): the two drives without FW89's own
 * folder on them, and its own suite's record stores. The natives ask here, below every Java class:
 * fw89.midp.Native is public, so a program can call it past FileConn.
 */
#pragma once

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <strings.h>

#include "platform/paths.h"

enum path_use {
	PATH_READ,   /* open for reading, look at, list */
	PATH_WRITE,  /* make or change a file */
	PATH_REMOVE, /* delete, rename, or give the name to something renamed */
	PATH_MKDIR,
};

struct path_rule {
	const char *drives[2];
	const char *own;     /* the suite's record stores, without a slash at the end */
	const char *jar;     /* the running jar: it and its .jad can be read wherever they are */
	const char *options; /* the suite's options file, to read */
};

/* The path without ".", "..", double slashes and one at its end, in place: the file systems then
   get the very name that was checked. False when it isn't absolute. */
static inline bool path_normal(char *path) {
	if (path[0] != '/')
		return false;
	size_t n = 0;
	for (const char *p = path; *p;) {
		p += strspn(p, "/");
		size_t len = strcspn(p, "/");
		if (len == 2 && p[0] == '.' && p[1] == '.') {
			while (n && path[--n] != '/')
				;
		} else if (len && !(len == 1 && p[0] == '.')) {
			path[n++] = '/';
			memmove(path + n, p, len);
			n += len;
		}
		p += len;
	}
	if (!n)
		path[n++] = '/';
	path[n] = 0;
	return true;
}

/* What path has after dir, from its slash on; "" for dir itself, NULL when it is elsewhere. */
static inline const char *path_below(const char *path, const char *dir) {
	size_t n = strlen(dir);
	return n && strncmp(path, dir, n) == 0 && (path[n] == '/' || !path[n]) ? path + n : NULL;
}

/* Whether a name at a drive's root is FW89's folder. FAT finds it in any case, with dots or spaces
   after it, and by a short name (FW89VA~1, or FW1A2B~1 with a hash) if a PC gave it one. */
static inline bool path_reserved(const char *name) {
	const char *own = strrchr(FW89_VAR, '/') + 1;
	size_t len = strcspn(name, "/");
	const char *tilde = memchr(name, '~', len);
	while (len && (name[len - 1] == '.' || name[len - 1] == ' '))
		len--;
	if (tilde && len <= 8 && strncasecmp(name, own, 2) == 0)
		return true;
	return len == strlen(own) && strncasecmp(name, own, len) == 0;
}

/* Makes the path normal: 0, or -EACCES when the suite may not use it so. */
static inline int path_check(const struct path_rule *r, char *path, enum path_use use) {
	if (!path_normal(path))
		return -EACCES;
	if (path_below(path, r->own) || (use == PATH_MKDIR && path_below(r->own, path)))
		return 0;
	if (use == PATH_READ) {
		size_t n = strlen(r->jar);
		if (strcmp(path, r->options) == 0 || strcmp(path, r->jar) == 0)
			return 0;
		if (n > 4 && strlen(path) == n && strncmp(path, r->jar, n - 3) == 0 &&
		        strcasecmp(path + n - 3, "jad") == 0)
			return 0;
	}
	for (size_t i = 0; i < sizeof(r->drives) / sizeof(r->drives[0]); i++) {
		const char *rest = path_below(path, r->drives[i]);
		if (rest && !*rest)
			return use == PATH_READ || use == PATH_MKDIR ? 0 : -EACCES;
		if (rest)
			return path_reserved(rest + 1) ? -EACCES : 0;
	}
	return -EACCES;
}
