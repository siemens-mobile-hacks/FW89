/* SPDX-License-Identifier: MIT */
/*
 * Who sets the clock: the user (fw89_time_set), the network ("Automatic time", TELEPHONY_EVT_TIME)
 * and, when the user asks, an internet time server. All through ui_clock_set() (ui/ui.h), which
 * tells the others.
 */
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include <bus/bus.h>
#include <fw89/settings.h>
#include <fw89/timer.h>
#include <telephony/telephony.h>

#include "clock.h"
#include "fw89_build.h"
#include "sdk_port.h"
#include "sntp.h"
#include "ui/sounds.h"
#include "ui/ui.h"

#define TIME_SERVER   "pool.ntp.org"
#define SYNC_STACK    (16 * 1024) /* getaddrinfo and the socket calls */
#define CLOCK_END     INT64_C(4102444800) /* 1 January 2100 */
#define MOVE_MIN_MS   2000

static struct telephony_time network; /* the last the network told, UI thread */
static atomic_bool sync_runs;
static atomic_int sync_result;

static void moved(int64_t seconds) {
	ui_sounds_clock_moved(seconds);
	struct ui_clock_moved m = {.moved_s = seconds};
	struct bus *b = sdk_port_bus();
	if (b)
		bus_publish(b, BUS_TOPIC_TIME, TIMED_EVT_CLOCK, &m, sizeof(m));
}

void ui_clock_zone_changed(void) {
	moved(0);
}

int ui_clock_set(const struct timespec *utc) {
	time_t was = time(NULL);
	if (clock_settime(CLOCK_REALTIME, utc))
		return -errno;
	moved((int64_t)utc->tv_sec - was);
	return 0;
}

/* The start of the day FW89 was built on: no right clock is before it. */
static int64_t built(void) {
	int y = 0, m = 0, d = 0;
	if (sscanf(FW89_BUILD_DATE, "%d-%d-%d", &y, &m, &d) != 3)
		return 0;
	struct tm tm = {.tm_year = y - 1900, .tm_mon = m - 1, .tm_mday = d};
	return timegm(&tm);
}

bool ui_clock_plausible(int64_t utc_s) {
	return utc_s >= built() && utc_s < CLOCK_END;
}

static int64_t now_ms(clockid_t clock) {
	struct timespec ts;
	clock_gettime(clock, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Sets the clock to utc_ms unless it is as good already. */
static int step(const char *who, int64_t utc_ms) {
	int64_t by = utc_ms - now_ms(CLOCK_REALTIME);
	if (llabs(by) < MOVE_MIN_MS)
		return 0;
	struct timespec ts = {.tv_sec = (time_t)(utc_ms / 1000), .tv_nsec = utc_ms % 1000 * 1000000};
	int ret = ui_clock_set(&ts);
	printf("clock: set by the %s, moved %lld ms: %d\n", who, (long long)by, ret);
	return ret;
}

static void network_apply(void) {
	int32_t on = 0, zone = 0;
	if (fw89_sys_get(FW89_SYS_TIME_AUTO, &on) < 0 || !on)
		return;
	int64_t utc_ms = network.utc * 1000 + now_ms(CLOCK_MONOTONIC) - network.mono_ms;
	/* A network with a wrong clock is not believed about the zone either. */
	if (network.has_utc && !ui_clock_plausible(network.utc)) {
		printf("clock: the network's time %lld refused\n", (long long)network.utc);
		return;
	}
	if (network.has_zone && network.zone_min >= -720 && network.zone_min <= 840 &&
	        fw89_sys_get(FW89_SYS_TIMEZONE_MIN, &zone) == 0 && zone != network.zone_min) {
		printf("clock: zone %d by the network\n", network.zone_min);
		fw89_sys_set(FW89_SYS_TIMEZONE_MIN, network.zone_min);
	}
	if (network.has_utc)
		step("network", utc_ms);
}

void ui_clock_network(const struct telephony_time *t) {
	network = *t;
	network_apply();
}

void ui_clock_auto_on(void) {
	network_apply();
}

static void *sync_thread(void *arg) {
	(void)arg;
	int64_t offset;
	int ret = sntp_fetch(TIME_SERVER, 123, &offset);
	if (!ret) {
		int64_t utc_ms = now_ms(CLOCK_MONOTONIC) + offset / 1000000;
		ret = ui_clock_plausible(utc_ms / 1000) ? step("time server", utc_ms) : -EBADMSG;
	}
	if (ret)
		printf("clock: time server: %d\n", ret);
	sync_result = ret;
	sync_runs = false;
	return NULL;
}

int fw89_time_sync_start(void) {
	if (atomic_exchange(&sync_runs, true))
		return -EBUSY;
	pthread_t thread;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, SYNC_STACK);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	int ret = pthread_create(&thread, &attr, sync_thread, NULL);
	pthread_attr_destroy(&attr);
	if (ret)
		sync_runs = false;
	return -ret;
}

int fw89_time_sync_result(void) {
	return sync_runs ? -EAGAIN : sync_result;
}
