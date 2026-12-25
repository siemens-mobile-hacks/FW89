/* SPDX-License-Identifier: MIT */
/* Setting the date and the time by hand (ui/sdk/sdk_ui.c). */
#undef NDEBUG
#include <assert.h>
#include <time.h>

time_t test_time(time_t *t);
#define time(p) test_time(p)
#include "../../../ui/sdk/sdk_ui.c"
#undef time

struct ui_test_cfg ui_test = {.clock_min = -1};
static int64_t set_to;

time_t test_time(time_t *t) {
	(void)t;
	return 1796741677; /* 2026-12-08 13:34:37 UTC */
}
void ui_now(int *h, int *m, int *wd, int *md, int *mo, int *y) {
	*h = 14, *m = 34, *wd = 2, *md = 8, *mo = 11, *y = 2026;
}
int ui_clock_set(const struct timespec *utc) {
	set_to = utc->tv_sec;
	return 0;
}
void ui_status_changed(void) {}

int main(void) {
	struct fw89_datetime t;
	fw89_now(&t);
	t.mday = 9;
	assert(!fw89_time_set(&t) && set_to == 1796741677 + 86400);
	t.mday = 8;
	t.min = 40;
	assert(!fw89_time_set(&t) && set_to == 1796741640 + 6 * 60);
	return 0;
}
