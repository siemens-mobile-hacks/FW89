/* SPDX-License-Identifier: MIT */
#undef NDEBUG
#include <assert.h>
#include <stdatomic.h>
#include "../../../ui/sdk/sdk_ui.c"

static int active, obsolete, calls;
static atomic_int wakes;
static uint32_t clock_ms;

static uint32_t tick_now(void) {
	return clock_ms;
}

void ui_port_wake(void) {
	atomic_fetch_add(&wakes, 1);
}

static void count_tick(void *ctx) {
	(*(int *)ctx)++;
}

static void event(void *ctx) {
	(void)ctx;
	if (!calls++) {
		fw89_timer_stop(obsolete);
		fw89_app_post(active);
	} else
		fw89_timer_stop(active);
}

static void *signal_worker(void *ctx) {
	(void)ctx;
	fw89_app_post(obsolete);
	for (int i = 0; i < 100; i++)
		fw89_app_post(active);
	return NULL;
}

int main(void) {
	fw89_app app = {0};
	int ticks = 0, normal = 0;
	obsolete = fw89_app_listen(&app, count_tick, &ticks);
	active = fw89_app_listen(&app, event, NULL);
	assert(obsolete > 0 && active > 0);
	pthread_t thread;
	assert(!pthread_create(&thread, NULL, signal_worker, NULL));
	assert(!pthread_join(thread, NULL));
	assert(wakes == 2 && !calls);
	posted_tick();
	assert(calls == 1 && !ticks && wakes == 3);
	posted_tick();
	fw89_app_post(active);
	posted_tick();
	assert(calls == 2 && !timers && wakes == 3);
	int unloaded = fw89_app_listen(&app, count_tick, &ticks);
	assert(unloaded > 0);
	fw89_app_post(unloaded);
	ui_sdk_forget_code((uintptr_t)count_tick, (uintptr_t)count_tick + 1);
	fw89_app_post(unloaded);
	posted_tick();
	assert(!ticks && !timers && wakes == 4);
	lv_init();
	lv_tick_set_cb(tick_now);
	int id = fw89_timer_start_foreground(&app, 100, count_tick, &ticks);
	int always = fw89_timer_start_repeating(&app, 100, count_tick, &normal);
	assert(id > 0 && always > 0);
	clock_ms = 500;
	lv_timer_handler();
	assert(ticks == 0 && normal == 1);
	ui_sdk_timer_front(&app);
	clock_ms += 100;
	lv_timer_handler();
	assert(ticks == 1 && normal == 2);
	ui_sdk_timer_front(NULL);
	clock_ms += 1000;
	lv_timer_handler();
	ui_sdk_timer_front(&app);
	lv_timer_handler();
	assert(ticks == 1 && normal == 3);
	clock_ms += 100;
	lv_timer_handler();
	assert(ticks == 2 && normal == 4);
	fw89_timer_stop(id);
	fw89_timer_stop(always);
	lv_deinit();
	return 0;
}
