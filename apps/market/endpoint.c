/* SPDX-License-Identifier: MIT */
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "endpoint.h"

/* Leave room in the request path for the catalog query or a file digest. */
#define BASE_PATH_MAX 128

static bool valid_host(const char *host) {
	const char *label = host;
	for (;;) {
		size_t n = strcspn(label, ".");
		if (!n || label[0] == '-' || label[n - 1] == '-' ||
		        strspn(label, "abcdefghijklmnopqrstuvwxyz0123456789-") != n)
			return false;
		if (!label[n])
			return true;
		label += n + 1;
	}
}

static bool valid_path(const char *path) {
	const char *allowed = "/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
	                      "-._~!$&'()*+,;=:@";
	while (*path) {
		path += strspn(path, allowed);
		if (!*path)
			return true;
		if (*path != '%' || !isxdigit((unsigned char)path[1]) || !isxdigit((unsigned char)path[2]))
			return false;
		path += 3;
	}
	return true;
}

int market_endpoint_parse(struct url *base, const char *text) {
	while (*text == ' ')
		text++;
	size_t len = strlen(text);
	while (len && text[len - 1] == ' ')
		len--;
	if (!len)
		return -EINVAL;
	if (len > URL_MAX)
		return -ENAMETOOLONG;
	for (size_t i = 0; i < len; i++)
		if ((unsigned char)text[i] <= ' ' || (unsigned char)text[i] >= 127)
			return -EINVAL;

	char address[URL_MAX + 1];
	const char *scheme = strncasecmp(text, "https://", 8) ? "https://" : "";
	int n = snprintf(address, sizeof(address), "%s%.*s", scheme, (int)len, text);
	if (n >= (int)sizeof(address))
		return -ENAMETOOLONG;
	const char *authority = address + 8;
	if (strpbrk(authority, "?#\\") || memchr(authority, '@', strcspn(authority, "/")))
		return -EINVAL;

	struct url parsed;
	int err = url_parse(&parsed, address);
	if (err)
		return err;
	if (!valid_host(parsed.host) || !valid_path(parsed.path))
		return -EINVAL;
	len = strlen(parsed.path);
	while (len && parsed.path[len - 1] == '/')
		parsed.path[--len] = '\0';
	if (len > BASE_PATH_MAX)
		return -ENAMETOOLONG;
	*base = parsed;
	return 0;
}

int market_endpoint_request(struct url *out, const struct url *base, const char *path) {
	if (!base->https || path[0] != '/' || path[1] == '/')
		return -EINVAL;
	*out = *base;
	int n = snprintf(out->path, sizeof(out->path), "%s%s", base->path, path);
	return n >= (int)sizeof(out->path) ? -ENAMETOOLONG : 0;
}
