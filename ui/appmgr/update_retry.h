/* SPDX-License-Identifier: MIT */
/* When the phone tries again to finish an approved system update (doc/system-updates.md). */
#pragma once

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#define UPDATE_RETRY_FIRST 60000u
#define UPDATE_RETRY_MAX   3600000u

struct update_room {
	bool card;     /* mounted */
	uint64_t disk; /* bytes free on the phone's */
	uint32_t apps; /* and in the apps area */
};

struct update_retry {
	uint32_t from, wait; /* ms: the last attempt's end, and how long to wait from it */
	bool blocked;        /* only more room or a card can help, or the user */
	struct update_room room; /* the most there was when it didn't do */
};

static inline void update_retry_started(struct update_retry *r, uint32_t now) {
	r->from = now;
	r->wait = !r->wait                          ? UPDATE_RETRY_FIRST
	          : r->wait < UPDATE_RETRY_MAX / 2 ? 2 * r->wait
	                                           : UPDATE_RETRY_MAX;
}

static inline void update_retry_ended(
        struct update_retry *r, uint32_t now, int err, const struct update_room *room) {
	r->from = now;
	r->blocked = err == -ENODEV || err == -ENOSPC || err == -EDQUOT || err == -EROFS;
	if (!r->blocked)
		return;
	r->room.card = room->card;
	if (room->disk > r->room.disk)
		r->room.disk = room->disk;
	if (room->apps > r->room.apps)
		r->room.apps = room->apps;
}

/* Something that matters has changed: the wait is over too. */
static inline void update_retry_free(struct update_retry *r) {
	if (r->blocked)
		*r = (struct update_retry){.from = r->from, .room = r->room};
}

static inline void update_retry_look(struct update_retry *r, const struct update_room *room) {
	if (!room->card)
		r->room.card = false;
	else if (!r->room.card)
		update_retry_free(r);
	if (room->disk > r->room.disk || room->apps > r->room.apps)
		update_retry_free(r);
}

static inline bool update_retry_due(const struct update_retry *r, uint32_t now) {
	return !r->blocked && now - r->from >= r->wait;
}
