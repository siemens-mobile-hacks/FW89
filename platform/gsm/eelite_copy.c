/* SPDX-License-Identifier: MIT */
#include "eelite_copy.h"

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <platform/flashmap.h>

#include "eeprom_region.h"

struct copy {
	struct copy *next;
	uint32_t id, size;
	uint8_t version;
	uint8_t data[];
};

static struct copy *copies;

static int load(uint32_t id, struct eelite_block *b) {
	uint32_t start, size;

	if (!eeprom_region(true, &start, &size))
		return -ENOENT;
	int ret = eelite_find((const uint8_t *)(uintptr_t)start, size, id, b);
	if (ret != 0 || b->data == b->inline_data)
		return ret;
	struct copy *c = malloc(sizeof(*c) + b->size);
	if (!c)
		return -ENOMEM;
	*c = (struct copy){.next = copies, .id = id, .size = b->size, .version = b->version};
	memcpy(c->data, b->data, b->size);
	b->data = c->data;
	copies = c;
	return 0;
}

int eelite_copy(uint32_t id, struct eelite_block *b) {
	for (const struct copy *c = copies; c; c = c->next) {
		if (c->id == id) {
			b->data = c->data;
			b->size = c->size;
			b->version = c->version;
			return 0;
		}
	}
	/* Refused before the storage is up and at the switch-off: nothing writes then. */
	const bool held = flashmap_apps_hold(true);
	const int ret = load(id, b);
	if (held)
		flashmap_apps_hold(false);
	return ret;
}
