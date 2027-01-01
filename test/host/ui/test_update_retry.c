/* SPDX-License-Identifier: MIT */
/* When the phone tries again to finish a system update (ui/appmgr/update_retry.h). */
#undef NDEBUG
#include <assert.h>

#include "../../../ui/appmgr/update_retry.h"

static struct update_retry r;
static uint32_t now = 0xffff0000u; /* the clock wraps during the first waits */

static bool due_after(uint32_t ms) {
	return !update_retry_due(&r, now + ms - 1) && update_retry_due(&r, now + ms);
}

static void fails(int err, struct update_room room) {
	update_retry_started(&r, now);
	now += 5000;
	update_retry_ended(&r, now, err, &room);
}

static bool helps(struct update_room room) {
	update_retry_look(&r, &room);
	return update_retry_due(&r, now);
}

int main(void) {
	const struct update_room room = {.card = true, .disk = 1000, .apps = 500};
	r.from = now;
	assert(update_retry_due(&r, now));
	/* The network: each wait is twice as long. */
	uint32_t wait = UPDATE_RETRY_FIRST;
	for (unsigned i = 0; i < 9; i++) {
		fails(-ETIMEDOUT, room);
		assert(due_after(wait));
		wait = 2 * wait < UPDATE_RETRY_MAX ? 2 * wait : UPDATE_RETRY_MAX;
	}

	/* No room, or no card: time alone doesn't help. */
	static const int errors[] = {-ENODEV, -ENOSPC, -EDQUOT, -EROFS};
	for (unsigned i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
		r = (struct update_retry){.from = now};
		fails(errors[i], room);
		assert(!update_retry_due(&r, now + UPDATE_RETRY_MAX));
		assert(!helps(room) && !helps((struct update_room){true, 900, 400}) && !helps(room));
		assert(helps((struct update_room){true, 1001, 0}));
		/* Files that come and go don't count as more room again and again. */
		fails(errors[i], (struct update_room){true, 800, 500});
		assert(!helps((struct update_room){true, 1000, 500}));
		assert(helps((struct update_room){true, 1000, 501}));
		fails(errors[i], room);
		update_retry_free(&r);
		assert(update_retry_due(&r, now));
	}

	/* A card that comes, also in the place of another one. */
	fails(-ENODEV, (struct update_room){false, 1000, 500});
	assert(!helps((struct update_room){false, 1000, 500}) && helps(room));
	fails(-ENODEV, room);
	assert(!helps(room) && !helps((struct update_room){false, 1000, 500}) && helps(room));
	return 0;
}
