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
	bool game; /* in the category Games; everything else is an application */
};

struct catalog {
	struct catalog_item *items;
	unsigned count, total;
};

/* Strings point into the writable response. The caller frees items and then the response. */
int fw89_catalog_read(struct catalog *out, char *data, size_t len, const char *platform,
        const char *model, bool updates);

enum catalog_channel {
	CATALOG_STABLE = 1,
	CATALOG_TESTING = 2,
	CATALOG_ONE_OFF = 4,
	CATALOG_STABLE_PLAN = 8,
	CATALOG_TESTING_PLAN = 16,
};
struct catalog_build {
	const char *commit, *name;
	bool testing;
};

/* What the server has for a phone. Older servers give no names. */
struct catalog_channels {
	int mask; /* enum catalog_channel */
	struct catalog_build *builds;
	unsigned count;
};
/* The caller frees builds and then the response, as above. */
int fw89_catalog_channels(struct catalog_channels *out, char *data, size_t len, const char *model);
