/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <string.h>

#include "path/path.h"

static bool is_dotdot(const char *s, size_t n) {
	return n == 2 && s[0] == '.' && s[1] == '.';
}

/*
 * The output never overtakes the input: each component after the first is preceded by at least
 * one slash in the input and by exactly one in the output.
 */
int path_normalize(char *path) {
	const bool abs = path[0] == '/';
	char *const out = path + abs;
	const char *in = path;
	size_t len = 0, fixed = 0; /* fixed: the leading ".." of a relative path */

	if (!*path)
		return -EINVAL;
	while (*in) {
		while (*in == '/')
			in++;
		if (!*in)
			break;
		const char *end = in;
		while (*end && *end != '/')
			end++;
		size_t n = (size_t)(end - in);
		const bool up = is_dotdot(in, n); /* the move below can overwrite it */
		if (n == 1 && in[0] == '.') {
			/* nothing */
		} else if (up && len > fixed) {
			size_t p = len;
			while (p > fixed && out[p - 1] != '/')
				p--;
			len = p > 0 ? p - 1 : 0;
		} else if (up && abs) {
			return -EINVAL;
		} else {
			if (len > 0)
				out[len++] = '/';
			memmove(out + len, in, n);
			len += n;
			if (up)
				fixed = len;
		}
		in = end;
	}
	if (len == 0 && !abs)
		out[len++] = '.';
	out[len] = '\0';
	return 0;
}

static int join(char *dst, size_t cap, const char *base, const char *rel) {
	size_t bl = strlen(base), rl = strlen(rel);

	if (bl + 1 + rl + 1 > cap)
		return -ENAMETOOLONG;
	memcpy(dst, base, bl);
	dst[bl] = '/';
	memcpy(dst + bl + 1, rel, rl + 1);
	return path_normalize(dst);
}

int path_join(char *dst, size_t cap, const char *base, const char *rel) {
	if (rel[0] == '/' || base[0] == '\0' || rel[0] == '\0') {
		const char *src = rel[0] == '\0' ? base : rel;
		size_t n = strlen(src);
		if (n + 1 > cap)
			return -ENAMETOOLONG;
		memcpy(dst, src, n + 1);
		return path_normalize(dst);
	}
	return join(dst, cap, base, rel);
}

int path_join_safe(char *dst, size_t cap, const char *root, const char *rel) {
	long depth = 0;

	if (root[0] != '/' || rel[0] == '\0')
		return -EINVAL;
	for (const char *p = rel; *p;) {
		while (*p == '/')
			p++;
		const char *end = p;
		while (*end && *end != '/')
			end++;
		size_t n = (size_t)(end - p);
		if (is_dotdot(p, n) && --depth < 0)
			return -EPERM;
		if (n > 0 && !is_dotdot(p, n) && !(n == 1 && p[0] == '.'))
			depth++;
		p = end;
	}
	while (*rel == '/')
		rel++;
	return join(dst, cap, root, rel);
}

bool path_is_within(const char *path, const char *dir) {
	size_t n = strlen(dir);

	if (n == 1 && dir[0] == '/')
		return path[0] == '/';
	return strncmp(path, dir, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

const char *path_basename(const char *path) {
	const char *slash = strrchr(path, '/');

	return slash ? slash + 1 : path;
}

size_t path_dirname_len(const char *path) {
	const char *slash = strrchr(path, '/');

	if (!slash)
		return 0;
	return slash == path ? 1 : (size_t)(slash - path);
}

const char *path_extension(const char *path) {
	const char *base = path_basename(path);
	const char *dot = strrchr(base, '.');

	return dot && dot != base ? dot + 1 : base + strlen(base);
}
