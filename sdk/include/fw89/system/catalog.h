/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct catalog_file {
	const char *name, *version, *title, *url, *sha256;
	unsigned size;
};

struct catalog_item {
	struct catalog_file file, bundle;
	const char *description, *release, *filename, *newer_sdk;
	const char *shots[8];
	unsigned nshots;
	uint16_t icon;
};

struct catalog {
	struct catalog_item *items;
	unsigned count, total;
};

/* Strings point into the writable response. The caller frees items and then the response. */
int fw89_catalog_read(struct catalog *out, char *data, size_t len, const char *platform,
        const char *model, bool updates);
