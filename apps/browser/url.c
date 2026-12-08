/* SPDX-License-Identifier: MIT */
/* URLs (url.h): enough of RFC 3986 for a browser that types addresses and follows links. */
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "url.h"

static bool iequal(const char *a, size_t n, const char *b) {
	return strlen(b) == n && !strncasecmp(a, b, n);
}

static void copy_lower(char *dst, size_t cap, const char *src, size_t n) {
	if (n >= cap)
		n = cap - 1;
	for (size_t i = 0; i < n; i++)
		dst[i] = (char)tolower((unsigned char)src[i]);
	dst[n] = '\0';
}

/* The port after the host's colon: digits only, 1 to 65535, and def is the default. */
static int parse_port(char *port, const char *s, size_t n, int def) {
	unsigned v = 0;

	if (n == 0 || n > 5)
		return -EINVAL;
	for (size_t i = 0; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return -EINVAL;
		v = v * 10 + (unsigned)(s[i] - '0');
	}
	if (!v || v > 65535)
		return -EINVAL;
	port[0] = '\0';
	if (v != (unsigned)def)
		snprintf(port, URL_PORT_MAX, "%u", v);
	return 0;
}

int url_parse(struct url *u, const char *text) {
	char buf[URL_MAX + 1];
	const char *authority, *path, *colon, *at, *hash;
	size_t n;

	while (*text == ' ' || *text == '\t')
		text++;
	n = strlen(text);
	while (n && (text[n - 1] == ' ' || text[n - 1] == '\t' || text[n - 1] == '\r' ||
	             text[n - 1] == '\n'))
		n--;
	if (n > URL_MAX)
		return -ENAMETOOLONG;
	memcpy(buf, text, n);
	buf[n] = '\0';
	text = buf;

	const char *scheme = strstr(text, "://");
	if (scheme) {
		size_t sn = (size_t)(scheme - text);

		if (!iequal(text, sn, "http") && !iequal(text, sn, "https"))
			return -EINVAL;
		u->https = iequal(text, sn, "https");
		text = scheme + 3;
	} else {
		u->https = false;
	}

	authority = text;
	u->port[0] = '\0';
	while (*text && *text != '/' && *text != '?' && *text != '#')
		text++;
	n = (size_t)(text - authority);
	at = memchr(authority, '@', n);
	if (at) {
		n -= (size_t)(at - authority) + 1;
		authority = at + 1;
	}
	if (!n)
		return -EINVAL;
	if (*authority == '[')
		return -EINVAL; /* IPv6 literals: not for this phone */
	colon = memchr(authority, ':', n);
	if (colon) {
		int ret = parse_port(u->port, colon + 1, n - (size_t)(colon - authority) - 1,
		                    u->https ? 443 : 80);

		if (ret < 0)
			return ret;
		n = (size_t)(colon - authority);
	}
	if (!n)
		return -EINVAL;
	if (n > URL_HOST_MAX)
		return -ENAMETOOLONG;
	copy_lower(u->host, sizeof(u->host), authority, n);

	path = *text ? text : "/";
	hash = strchr(path, '#');
	n = hash ? (size_t)(hash - path) : strlen(path);
	if (*path == '?') {
		if (n + 1 >= sizeof(u->path))
			return -ENAMETOOLONG;
		u->path[0] = '/';
		memcpy(u->path + 1, path, n + 1);
	} else {
		if (n >= sizeof(u->path))
			return -ENAMETOOLONG;
		memcpy(u->path, path, n);
		u->path[n] = '\0';
	}
	return 0;
}

int url_port(const struct url *u) {
	return u->port[0] ? atoi(u->port) : u->https ? 443 : 80;
}

char *url_text(const struct url *u, char *buf, size_t len) {
	snprintf(buf, len, "%s://%s%s%s%s", u->https ? "https" : "http", u->host, u->port[0] ? ":" : "",
	         u->port, u->path);
	return buf;
}

/* Removes "." and ".." segments from an absolute path, keeping a trailing slash when the path
   ends in "/", "/." or "/..". */
static void normalise(char *path) {
	char out[URL_MAX];
	size_t n = strlen(path), o = 1, i = 0;
	bool trailing = n && path[n - 1] == '/';

	out[0] = '/';
	while (i < n) {
		while (i < n && path[i] == '/')
			i++;
		if (i >= n)
			break;
		size_t start = i, len;

		while (i < n && path[i] != '/')
			i++;
		len = i - start;
		bool last = i >= n || (i == n - 1 && path[i] == '/');
		bool dots = path[start] == '.' && (len == 1 || (len == 2 && path[start + 1] == '.'));

		if (dots) {
			if (len == 2 && o > 1) {
				while (o > 1 && out[o - 1] != '/')
					o--;
				if (o > 1)
					o--;
			}
			if (last)
				trailing = true;
			continue;
		}
		if (o + len + 1 >= sizeof(out))
			break;
		if (o > 1)
			out[o++] = '/';
		memcpy(out + o, path + start, len);
		o += len;
		if (last)
			trailing = false;
	}
	if (trailing && o > 1 && out[o - 1] != '/')
		out[o++] = '/';
	out[o] = '\0';
	strcpy(path, out);
}

int url_join(struct url *out, const struct url *base, const char *ref) {
	char path[URL_MAX * 2 + 2];
	const char *hash;
	size_t n;
	if (strstr(ref, "://"))
		return url_parse(out, ref);
	if (ref[0] == '/' && ref[1] == '/') {
		char absolute[URL_MAX + 8]; /* "//" and at most "https:" before the reference */

		if (strlen(ref) + 6 >= sizeof(absolute))
			return -ENAMETOOLONG;
		strcpy(absolute, base->https ? "https:" : "http:");
		strcpy(absolute + (base->https ? 6 : 5), ref);
		return url_parse(out, absolute);
	}
	*out = *base;
	while (*ref == ' ' || *ref == '\t')
		ref++;
	hash = strchr(ref, '#');
	n = hash ? (size_t)(hash - ref) : strlen(ref);
	if (!n)
		return 0;
	if (ref[0] == '?') {
		const char *q = strchr(base->path, '?');
		size_t base_len = q ? (size_t)(q - base->path) : strlen(base->path);

		if (base_len + n >= sizeof(path))
			return -ENAMETOOLONG;
		memcpy(path, base->path, base_len);
		memcpy(path + base_len, ref, n + 1);
	} else if (ref[0] == '/') {
		if (n >= sizeof(path))
			return -ENAMETOOLONG;
		memcpy(path, ref, n);
		path[n] = '\0';
	} else {
		const char *slash = strrchr(base->path, '/');
		size_t dir = slash ? (size_t)(slash - base->path) + 1 : 0;

		if (dir + n >= sizeof(path))
			return -ENAMETOOLONG;
		memcpy(path, base->path, dir);
		memcpy(path + dir, ref, n);
		path[dir + n] = '\0';
	}
	/* The query is not part of the segments. */
	char *q = strchr(path, '?');
	char query[URL_MAX];

	query[0] = '\0';
	if (q) {
		snprintf(query, sizeof(query), "%s", q);
		*q = '\0';
	}
	normalise(path);
	n = strlen(path);
	if (n + strlen(query) >= sizeof(out->path))
		return -ENAMETOOLONG;
	memcpy(out->path, path, n + 1);
	strcat(out->path, query);
	return 0;
}
