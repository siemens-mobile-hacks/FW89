/* SPDX-License-Identifier: MIT */
/* What the browser needs of a URL (url.c): http, a host, a port, a path. */
#pragma once

#include <stddef.h>

#define URL_MAX 255 /* the editor's length, the whole URL */

enum {
	URL_HOST_MAX = 63,
	URL_PORT_MAX = 6, /* ":" and five digits */
};

struct url {
	char host[URL_HOST_MAX + 1];
	char port[URL_PORT_MAX]; /* "" for the default (80) */
	char path[URL_MAX];      /* "/", with a query; no fragment */
};

/* Parses an http URL: "http://host[:port][/path...]", or the same without the scheme, or
   "host:port/path". The scheme and the host are lower-cased, a fragment is dropped. 0,
   -EINVAL for what cannot be an address (another scheme, no host, a bad port),
   -ENAMETOOLONG when a part doesn't fit. */
int url_parse(struct url *u, const char *text);
/* The URL as text, "http://host[:port]/path" (the port only when it isn't 80). Returns buf. */
char *url_text(const struct url *u, char *buf, size_t len);
/* The port as a number. */
int url_port(const struct url *u);
/* Joins a reference onto a base URL: "/path", "a/b", "../up", "?q", "//host/x" or an absolute
   http URL, with "." and ".." segments removed. 0, or the errors of url_parse(). */
int url_join(struct url *out, const struct url *base, const char *ref);
