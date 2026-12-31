/* SPDX-License-Identifier: MIT */
#pragma once
#include <fw89/contacts.h>
#include <fw89/fs.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define PHOTO_EDGE 40
struct contact_photo {
	uint16_t w, h, px[PHOTO_EDGE * PHOTO_EDGE];
};
/* Contact ids only last until restart. Use the primary number and name, including
   the name for contacts without a number. */
static inline int photo_path(const struct fw89_contact *c, char *path) {
	uint64_t hash = 14695981039346656037ULL;
	const char *keys[] = {c->name, c->numbers[0].number};
	for (unsigned i = 0; i < 2; i++) {
		const unsigned char *p = (const unsigned char *)keys[i];
		do {
			hash = (hash ^ *p) * 1099511628211ULL;
		} while (*p++);
	}
	char name[32];
	snprintf(name, sizeof(name), "photo%08x%08x", (unsigned)(hash >> 32), (unsigned)hash);
	return fw89_app_get_file_path("contacts", name, path, 128);
}
static inline bool photo_read(const struct fw89_contact *c, struct contact_photo *out) {
	char path[128];
	if (photo_path(c, path))
		return false;
	int fd = fw89_file_open_read(path);
	if (fd < 0)
		return false;
	bool ok = read(fd, out, sizeof(*out)) == sizeof(*out) && out->w && out->h &&
	          out->w <= PHOTO_EDGE && out->h <= PHOTO_EDGE;
	close(fd);
	return ok;
}
