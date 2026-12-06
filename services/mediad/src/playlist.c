/* SPDX-License-Identifier: MIT */
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include "internal.h"
#include "tags/textconv.h"

#define LINE_MAX_BYTES 1024

bool md_path_normalize(char *path) {
	char *out = path, *in = path;

	if (path[0] != '/')
		return false;
	while (*in) {
		while (*in == '/')
			in++;
		if (!*in)
			break;
		char *end = strchr(in, '/');
		size_t n = end ? (size_t)(end - in) : strlen(in);
		if (n == 1 && in[0] == '.') {
			/* skip */
		} else if (n == 2 && in[0] == '.' && in[1] == '.') {
			if (out == path)
				return false;
			while (out > path && *--out != '/')
				;
		} else {
			*out++ = '/';
			memmove(out, in, n);
			out += n;
		}
		in += n;
	}
	if (out == path)
		*out++ = '/';
	*out = '\0';
	return true;
}

static bool ends_with_nocase(const char *s, const char *suffix) {
	size_t n = strlen(s), k = strlen(suffix);

	if (k > n)
		return false;
	for (size_t i = 0; i < k; i++) {
		char c = s[n - k + i];
		if (c >= 'A' && c <= 'Z')
			c = (char)(c + 32);
		if (c != suffix[i])
			return false;
	}
	return true;
}

static int entry(
        const char *dir, char *line, bool utf8, uint8_t legacy, md_playlist_cb cb, void *ctx) {
	char conv[LINE_MAX_BYTES * 3], full[MDX_PATH_MAX];
	size_t n;

	while (*line == ' ' || *line == '\t')
		line++;
	n = strlen(line);
	while (n > 0 && (line[n - 1] == ' ' || line[n - 1] == '\t' || line[n - 1] == '\r'))
		line[--n] = '\0';
	if (n == 0 || line[0] == '#')
		return 0;
	if (strstr(line, "://"))
		return 0; /* URLs: not v1 */
	conv[0] = '\0';
	if (utf8 || tx_is_utf8_nonascii((const uint8_t *)line, n))
		tx_append_utf8(TX_UTF8, (const uint8_t *)line, n, conv, sizeof(conv));
	else
		tx_append_utf8(legacy == TAGS_LEGACY_CP1251 ? TX_CP1251 : TX_LATIN1, (const uint8_t *)line,
		        n, conv, sizeof(conv));
	for (char *p = conv; *p; p++) {
		if (*p == '\\')
			*p = '/';
	}
	/* Drive letters (D17): such a path can't be resolved on FW89. */
	if (((conv[0] >= 'A' && conv[0] <= 'Z') || (conv[0] >= 'a' && conv[0] <= 'z')) &&
	        conv[1] == ':')
		return 0;
	if (conv[0] == '/') {
		if (strlen(conv) >= sizeof(full))
			return 0;
		strcpy(full, conv);
	} else {
		if (strlen(dir) + 1 + strlen(conv) >= sizeof(full))
			return 0;
		strcpy(full, dir);
		strcat(full, "/");
		strcat(full, conv);
	}
	if (!md_path_normalize(full))
		return 0;
	return cb(ctx, full) < 0 ? -1 : 1;
}

int md_playlist_read(const char *path, uint8_t legacy, md_playlist_cb cb, void *ctx) {
	char dir[MDX_PATH_MAX], line[LINE_MAX_BYTES + 1], buf[512];
	size_t len = 0;
	bool utf8 = ends_with_nocase(path, ".m3u8"), first = true, skipping = false;
	int fd, seen = 0;
	ssize_t got;

	if (strlen(path) >= sizeof(dir))
		return -1;
	strcpy(dir, path);
	char *slash = strrchr(dir, '/');
	if (!slash)
		return -1;
	*slash = '\0';
	if (dir[0] == '\0')
		strcpy(dir, "/");
	fd = open(path, O_RDONLY);
	if (fd < 0)
		return -1;
	while ((got = read(fd, buf, sizeof(buf))) > 0) {
		for (ssize_t i = 0; i < got; i++) {
			char c = buf[i];
			if (c != '\n') {
				if (len < LINE_MAX_BYTES)
					line[len++] = c;
				else
					skipping = true;
				continue;
			}
			line[len] = '\0';
			char *l = line;
			if (first && (uint8_t)l[0] == 0xEF && (uint8_t)l[1] == 0xBB && (uint8_t)l[2] == 0xBF) {
				l += 3;
				utf8 = true;
			}
			first = false;
			if (!skipping) {
				int r = entry(dir, l, utf8, legacy, cb, ctx);
				if (r < 0) {
					close(fd);
					return seen;
				}
				seen += r;
			}
			len = 0;
			skipping = false;
		}
	}
	if (len > 0 && !skipping) {
		line[len] = '\0';
		char *l = line;
		if (first && (uint8_t)l[0] == 0xEF && (uint8_t)l[1] == 0xBB && (uint8_t)l[2] == 0xBF) {
			l += 3;
			utf8 = true;
		}
		if (entry(dir, l, utf8, legacy, cb, ctx) > 0)
			seen++;
	}
	close(fd);
	return got < 0 ? -1 : seen;
}
