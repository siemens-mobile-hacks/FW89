/* SPDX-License-Identifier: MIT */
/* Read-only S66 battery monitor. No charger control, screen policy or automatic shutdown. */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <platform/power.h>
#include <powerd/powerd.h>

#include "sgold_gauge.h"

#define SAMPLE_MS  2000u
#define PUBLISH_MS 60000u

static struct powerd_status status = {.screen.state = POWERD_SCREEN_ON, .mode = POWERD_MODE_NORMAL};

static uint32_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

static int sample(struct powerd_battery *out) {
	struct power_battery bat;
	int ret = power_battery_read(&bat);
	if (ret < 0)
		return ret;
	uint8_t pct = s66_percent(bat.mv);
	*out = (struct powerd_battery){
	        .mv = bat.mv, .raw_mv = bat.mv, .percent = pct, .capacity = pct};
	return 0;
}

static void *monitor(void *arg) {
	struct bus *bus = arg;
	uint32_t last = now_ms(), published = last;
	for (;;) {
		uint32_t now = now_ms();
		if (now - last >= SAMPLE_MS) {
			last = now;
			uint16_t mv = status.battery.mv;
			if (sample(&status.battery) == 0 && (status.battery.mv != mv || now - published >= PUBLISH_MS)) {
				bus_publish(bus, BUS_TOPIC_BATTERY, POWERD_EVT_BATTERY, &status.battery,
				        sizeof(status.battery));
				published = now;
			}
		}
		struct bus_msg msg;
		if (bus_recv(bus, &msg, (int)(SAMPLE_MS - (now - last))) < 0)
			continue;
		bool answer = msg.h.kind == BUS_K_REQUEST || msg.h.kind == BUS_K_CALL;
		if (!answer && msg.h.kind != BUS_K_SEND)
			continue;
		if (msg.h.type == POWERD_REQ_POWEROFF) {
			if (answer)
				bus_reply(bus, &msg, 0, NULL, 0);
			printf("powerd: sync\n");
			fflush(stdout);
			sync();
			power_off();
		}
		if (!answer)
			continue;
		if (msg.h.type == POWERD_REQ_STATUS) {
			struct powerd_status fresh = status;
			int ret = sample(&fresh.battery);
			bus_reply(bus, &msg, ret, &fresh, sizeof(fresh));
		} else
			bus_reply(bus, &msg, -ENOTSUP, NULL, 0);
	}
	return NULL;
}

int powerd_start(void) {
	int ret = power_init();
	if (ret == 0)
		ret = sample(&status.battery);
	if (ret < 0)
		return ret;
	struct bus *bus = bus_open(BUS_EP_POWERD, 0);
	if (!bus)
		return -errno;
	printf("powerd: S66 battery mv=%u percent=%u\n", status.battery.mv, status.battery.percent);
	pthread_attr_t attr;
	pthread_t th;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 8192);
	ret = pthread_create(&th, &attr, monitor, bus);
	pthread_attr_destroy(&attr);
	if (ret != 0) {
		bus_close(bus);
		return -ret;
	}
	pthread_detach(th);
	return POWERD_MODE_NORMAL;
}
