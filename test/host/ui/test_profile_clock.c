/* SPDX-License-Identifier: MIT */
/* A profile for some hours while the clock is set (ui/sdk/sounds.c, clock.c): it ends as much later
 * as before, from the clock's step on and also when nobody hears of it. */
#undef NDEBUG
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

int test_settime(clockid_t c, const struct timespec *ts);
time_t test_time(time_t *t);
#define clock_settime test_settime
#define time(p)       test_time(p)
#include "../../../ui/sdk/clock.c"
#include "../../../ui/sdk/sounds.c"

#define START 1798135200

static atomic_llong real_s = START;
static int32_t values[32];
static bool on_disk = true;
struct ui_power ui_power;

int test_settime(clockid_t c, const struct timespec *ts) {
	assert(c == CLOCK_REALTIME);
	real_s = ts->tv_sec;
	return 0;
}

/* A step of another thread that comes while the time is read. */
static pthread_t other;
static bool step_meanwhile;
static void *step_on(void *arg) {
	(void)arg;
	assert(!ui_clock_set(&(struct timespec){.tv_sec = real_s + 86400}));
	return NULL;
}

time_t test_time(time_t *t) {
	assert(!t);
	time_t now = (time_t)real_s;
	if (step_meanwhile) {
		step_meanwhile = false;
		assert(!pthread_create(&other, NULL, step_on, NULL));
		nanosleep(&(struct timespec){.tv_nsec = 50000000}, NULL);
	}
	return now;
}

/* The event is lost, as with a full queue. */
struct bus *sdk_port_bus(void) { return (struct bus *)&real_s; }
int bus_publish(struct bus *b, enum bus_topic t, uint16_t type, const void *d, size_t n) {
	(void)b; (void)t; (void)type; (void)d; (void)n;
	return 0;
}
void ui_status_changed(void) {}
int fw89_settings_open(const struct fw89_settings_definition *d, fw89_settings **out) {
	(void)d;
	*out = on_disk ? (fw89_settings *)values : NULL;
	return *out ? 0 : -1;
}
int fw89_settings_get_int(fw89_settings *s, uint16_t id, int32_t *out) { (void)s; *out = values[id];
	return 0; }
int fw89_settings_set_int(fw89_settings *s, uint16_t id, int32_t v) {
	(void)s;
	values[id] = v;
	return 0;
}

static void clock_to(int64_t s) {
	assert(!ui_clock_set(&(struct timespec){.tv_sec = s}));
}

static void *steps(void *arg) {
	(void)arg;
	for (int i = 0; i < 20000; i++)
		clock_to(i % 2 ? START : START + 5 * 86400);
	return NULL;
}

int main(void) {
	/* Set before /data was there: the profile kept from then ends later all the same. */
	ui_power.starting = true;
	values[K_CURRENT] = 1;
	values[K_UNTIL] = START / 60 + 60;
	clock_to(START + 86400);
	assert(!fw89_sound_profile_minutes_left());
	ui_power.starting = false;
	assert(fw89_sound_profile_minutes_left() == 60);

	assert(!fw89_sound_profile_activate(2, 0) && !fw89_sound_profile_activate(1, 120));
	/* Hours on and days back: the tick comes before any event. */
	clock_to(START + 200000);
	assert(ui_ring_tick() == 60000 && fw89_sound_profile_current() == 1 && fw89_sound_profile_minutes_left() == 120);
	clock_to(START - 30 * 86400);
	assert(ui_ring_tick() == 60000 && fw89_sound_profile_current() == 1 && fw89_sound_profile_minutes_left() == 120);
	/* Chosen right after a step: moved by the steps after it only. */
	clock_to(START);
	assert(!fw89_sound_profile_activate(1, 180) && fw89_sound_profile_minutes_left() == 180);
	assert(fw89_sound_profile_minutes_left() == 180);
	/* Small steps add up. */
	for (int i = 1; i <= 60; i++)
		clock_to(START + i * 30);
	assert(fw89_sound_profile_minutes_left() == 180);
	/* The time passes, and it ends. */
	real_s += 179 * 60;
	assert(ui_ring_tick() == 60000 && fw89_sound_profile_current() == 1);
	real_s += 60;
	ui_ring_tick();
	assert(fw89_sound_profile_current() == 2 && !values[K_UNTIL]);

	/* From another thread, as the time server's answer: never seen half done. */
	clock_to(START);
	assert(!fw89_sound_profile_activate(1, 60));
	step_meanwhile = true;
	assert(fw89_sound_profile_minutes_left() == 60);
	pthread_join(other, NULL);
	assert(fw89_sound_profile_minutes_left() == 60);
	clock_to(START);
	pthread_t t;
	assert(!pthread_create(&t, NULL, steps, NULL));
	for (int i = 0; i < 200000; i++)
		assert(fw89_sound_profile_minutes_left() == 60);
	pthread_join(t, NULL);
	assert(fw89_sound_profile_minutes_left() == 60 && fw89_sound_profile_current() == 1);
	return 0;
}
