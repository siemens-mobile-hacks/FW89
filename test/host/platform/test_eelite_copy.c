/* SPDX-License-Identifier: MIT */
/*
 * platform/gsm/eelite_copy.c: a block's data is a copy in RAM, made once with the flash held, so
 * that nothing reads the partition later. The partition is a fake eelite_find().
 */
#include <errno.h>
#include <stdbool.h>

#include <board.h>
#include <platform/flashmap.h>

#include "check.h"
#include "eelite_copy.h"

static uint8_t flash[64];
static unsigned looks, holds;
static bool held, refuse;

const struct fw89_board *fw89_board(void) {
	static const struct fw89_board b = {.eelite = 0xA0020000u};

	return &b;
}

bool flashmap_apps_hold(bool on) {
	if (on && refuse)
		return false;
	CHECK(held != on);
	held = on;
	holds += on;
	return true;
}

int eelite_find(const uint8_t *region, uint32_t size, uint32_t id, struct eelite_block *b) {
	CHECK_INT((uintptr_t)region, 0xA0020000u);
	CHECK_INT(size, 0x20000);
	CHECK(held || refuse);
	looks++;
	if (id == 9)
		return -ENOENT;
	b->version = (uint8_t)id;
	if (id == 1) {
		b->size = 4;
		memset(b->inline_data, 0x11, sizeof(b->inline_data));
		b->data = b->inline_data;
		return 0;
	}
	b->size = id == 2 ? sizeof(flash) : 32;
	b->data = flash;
	return 0;
}

int main(void) {
	struct eelite_block a, b;

	memset(flash, 0x5A, sizeof(flash));
	CHECK_INT(eelite_copy(2, &a), 0);
	CHECK(a.data != flash && a.size == sizeof(flash) && a.version == 2);
	CHECK(!memcmp(a.data, flash, sizeof(flash)));
	CHECK_INT(eelite_copy(3, &b), 0);
	CHECK(b.data != a.data && b.size == 32 && b.version == 3);
	CHECK(!held && holds == 2 && looks == 2);

	/* The chip is being written: its status instead of the data. */
	memset(flash, 0x40, sizeof(flash));
	CHECK(a.data[0] == 0x5A && a.data[63] == 0x5A);
	CHECK_INT(eelite_copy(2, &b), 0);
	CHECK(b.data == a.data && b.size == sizeof(flash) && b.version == 2);
	CHECK(looks == 2);

	CHECK_INT(eelite_copy(1, &b), 0);
	CHECK(b.data == b.inline_data && b.size == 4);
	CHECK_INT(eelite_copy(9, &b), -ENOENT);
	CHECK(!held);

	refuse = true; /* before the storage is up, or the flash doesn't answer */
	CHECK_INT(eelite_copy(9, &b), -EAGAIN);
	CHECK_INT(eelite_copy(4, &b), 0);
	CHECK(b.data[0] == 0x40 && !held);
	return failures != 0;
}
