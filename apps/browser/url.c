/* SPDX-License-Identifier: MIT */
/* URLs (url.h): enough of RFC 3986 for a browser that types addresses and follows links. */
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/system/url.h>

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

/* A query value or a path segment can contain another URL. */
static const char *scheme_end(const char *text) {
	const char *end = text + strcspn(text, ":/?#");
	return !strncmp(end, "://", 3) ? end : NULL;
}

/* "mailto:", "tel:", "javascript:" and the like. */
static bool other_scheme(const char *text) {
	size_t n = strspn(text, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-.");
	return isalpha((unsigned char)*text) && text[n] == ':';
}

static bool request_safe(const char *s, size_t n) {
	for (size_t i = 0; i < n; i++)
		if ((unsigned char)s[i] <= ' ' || s[i] == 127)
			return false;
	return true;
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
	if (!request_safe(text, n))
		return -EINVAL;
	memcpy(buf, text, n);
	buf[n] = '\0';
	text = buf;

	const char *scheme = scheme_end(text);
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

	path = *text && *text != '#' ? text : "/";
	hash = strchr(path, '#');
	n = hash ? (size_t)(hash - path) : strlen(path);
	if (*path == '?') {
		if (n + 1 >= sizeof(u->path))
			return -ENAMETOOLONG;
		u->path[0] = '/';
		memcpy(u->path + 1, path, n);
		u->path[n + 1] = 0;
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

/* Each segment includes its leading slash. Keep empty segments (including the last)
   and move the query intact. Removing dot segments can only shorten an absolute path. */
static void normalise(char *path) {
	char *dst = path;
	const char *src = path;
	while (*src == '/') {
		const char *segment = ++src;
		size_t len = strcspn(segment, "/?");
		src += len;
		if ((len == 1 || (len == 2 && segment[1] == '.')) && segment[0] == '.') {
			if (len == 2)
				while (dst > path && *--dst != '/')
					;
			if (*src != '/')
				*dst++ = '/';
		} else {
			*dst++ = '/';
			memmove(dst, segment, len);
			dst += len;
		}
	}
	memmove(dst, src, strlen(src) + 1);
}

static int absolute_url(struct url *out, const char *text) {
	int err = url_parse(out, text);
	if (!err)
		normalise(out->path);
	return err;
}

int url_join(struct url *out, const struct url *base, const char *ref) {
	while (*ref == ' ' || *ref == '\t')
		ref++;
	if (scheme_end(ref))
		return absolute_url(out, ref);
	if (other_scheme(ref))
		return -EINVAL;
	if (ref[0] == '/' && ref[1] == '/') {
		char absolute[URL_MAX + 8];
		if (snprintf(absolute, sizeof(absolute), "%s:%s", base->https ? "https" : "http", ref) >=
		        (int)sizeof(absolute))
			return -ENAMETOOLONG;
		return absolute_url(out, absolute);
	}
	*out = *base;
	size_t n = strcspn(ref, "#");
	if (!request_safe(ref, n))
		return -EINVAL;
	if (!n)
		return 0;

	/* Replacing a query keeps the whole path. A relative path keeps only its directory. */
	size_t prefix = 0;
	if (*ref != '/') {
		prefix = strcspn(base->path, "?");
		if (*ref != '?')
			while (prefix && base->path[prefix - 1] != '/')
				prefix--;
	}
	char path[URL_MAX * 2 + 2];
	if (prefix + n >= sizeof(path))
		return -ENAMETOOLONG;
	memcpy(path, base->path, prefix);
	memcpy(path + prefix, ref, n);
	path[prefix + n] = 0;
	if (*ref != '?')
		normalise(path);
	if (strlen(path) >= sizeof(out->path))
		return -ENAMETOOLONG;
	strcpy(out->path, path);
	return 0;
}
