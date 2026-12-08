/* SPDX-License-Identifier: MIT */
/*
 * The registration as the UI shows it (telephony/telephony.h): layer23's state
 * (osmo_l23_status()) twice a second, published on the bus whenever it changes.
 */
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <bus/bus.h>
#include <osmo_l23_status.h>
#include <telephony/telephony.h>

#include "status.h"

#define POLL_US 500000

static struct telephony_status last;
static bool have_last;

int telephony_status(struct telephony_status *out) {
	struct l23_status l23;
	int ret = osmo_l23_status(&l23);

	if (ret != 0)
		return ret;
	out->registration = l23.registration;
	out->signal = l23.signal;
	memcpy(out->operator, l23.operator, sizeof(out->operator));
	return 0;
}

static void *status_thread(void *arg) {
	struct bus *bus = bus_open(BUS_EP_TELEPHONY, 0);

	(void)arg;
	for (;;) {
		struct telephony_status now;

		if (telephony_status(&now) == 0 && bus &&
		    (!have_last || memcmp(&now, &last, sizeof(now)) != 0)) {
			static const char *const names[] = {"off", "searching", "unregistered",
			                                    "registered", "roaming"};

			bus_publish(bus, BUS_TOPIC_TELEPHONY, TELEPHONY_EVT_STATUS, &now, sizeof(now));
			last = now;
			have_last = true;
			printf("telephony: %s %s signal %u\n", names[now.registration],
			       now.operator[0] ? now.operator : "-", now.signal);
		}
		usleep(POLL_US);
	}
	return NULL;
}

int telephony_status_start(void) {
	pthread_t tid;
	pthread_attr_t attr;

	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 8192);
	int ret = -pthread_create(&tid, &attr, status_thread, NULL);
	pthread_attr_destroy(&attr);
	if (ret == 0)
		pthread_detach(tid);
	return ret;
}
