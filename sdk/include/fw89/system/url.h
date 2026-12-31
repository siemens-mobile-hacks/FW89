/* SPDX-License-Identifier: MIT */
/* What the app store needs of a URL (apps/market/url.c): http or https, a host, a port, a path. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define URL_MAX 255 /* the editor's length, the whole URL */

enum {
	/* A mirror prefix, catalog parameters and the percent-encoded UTF-8 query. */
	MARKET_BASE_MAX = 128,
	MARKET_QUERY_MAX = 32,
	MARKET_QUERY_BYTES = MARKET_QUERY_MAX * 4,
	MARKET_REQUEST_MAX = 128 + MARKET_QUERY_BYTES * 3,
	URL_PATH_MAX = MARKET_BASE_MAX + MARKET_REQUEST_MAX,
	URL_HOST_MAX = 63,
	URL_PORT_MAX = 6, /* ":" and five digits */
};

struct url {
	char host[URL_HOST_MAX + 1];
	char port[URL_PORT_MAX]; /* "" for the default (80, or 443 for https) */
	char path[URL_PATH_MAX];      /* "/", with a query; no fragment */
	bool https;
};

/* Parses an http or https URL: "http://host[:port][/path...]", "https://host[:port][/path...]",
   or the same without the scheme (then http), or "host:port/path". The scheme and the host are
   lower-cased, a fragment is dropped. 0, -EINVAL for what cannot be an address (another scheme,
   no host, a bad port), -ENAMETOOLONG when a part doesn't fit. */
int url_parse(struct url *u, const char *text);
/* The URL as text, "http://host[:port]/path" or "https://host[:port]/path" (the port only when
   it isn't the scheme's default). Returns buf. */
char *url_text(const struct url *u, char *buf, size_t len);
/* The port as a number. */
int url_port(const struct url *u);
/* Joins a reference onto a base URL: "/path", "a/b", "../up", "?q", "//host/x" (the base's
   scheme) or an absolute http or https URL, with "." and ".." segments removed. 0, or the
   errors of url_parse(). */
int url_join(struct url *out, const struct url *base, const char *ref);
