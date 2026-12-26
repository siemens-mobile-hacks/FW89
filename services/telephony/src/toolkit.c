/* SPDX-License-Identifier: MIT */
/*
 * SIM Toolkit (doc/gsm.md, "SIM Toolkit"). The card may work for seconds, so siegsm_stk_run() gets a
 * thread of its own, only while there is something to do. The status thread starts it.
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <siegsm/gsm_l1.h>

#include "sms_internal.h"
#include "status.h"
#include "toolkit.h"

#define STACK_SIZE 6144

/* A poll goes out a little before its time, as the stock's (EL71 A09BB832). */
#define EARLY_MS 400
#define RETRY_MS 1000

static pthread_mutex_t card = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
/* Under lock. */
static struct siegsm_menu *menu;
static bool running, polling;
static unsigned every_ms; /* 0: the card asks for no polls */
static int64_t next_ms;

static int64_t now_ms(void) {
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void on_menu(const struct siegsm_menu *m) {
	struct siegsm_menu *copy = m ? malloc(sizeof(*copy)) : NULL;

	if (copy)
		*copy = *m;
	pthread_mutex_lock(&lock);
	struct siegsm_menu *old = menu;
	menu = copy;
	pthread_mutex_unlock(&lock);
	free(old);
	if (m)
		printf("telephony: SIM menu, %u items\n", m->count);
}

static void on_poll(unsigned seconds) {
	pthread_mutex_lock(&lock);
	bool changed = every_ms != seconds * 1000u;
	every_ms = seconds * 1000u;
	next_ms = now_ms() + every_ms - EARLY_MS;
	pthread_mutex_unlock(&lock);
	if (changed)
		printf("telephony: SIM polls every %u s\n", seconds);
}

static const struct siegsm_stk_app app = {gsm_l1_sim, on_menu, telephony_sms_card_text, on_poll};

void telephony_toolkit_due(void *ctx) {
	(void)ctx;
	telephony_status_wake();
}

static void *work(void *arg) {
	pthread_mutex_lock(&card);
	siegsm_stk_run(&app, arg != NULL);
	pthread_mutex_unlock(&card);
	pthread_mutex_lock(&lock);
	running = false;
	if (polling)
		next_ms = now_ms() + every_ms - EARLY_MS;
	pthread_mutex_unlock(&lock);
	telephony_status_wake();
	return NULL;
}

static int start(bool poll) {
	pthread_t tid;
	pthread_attr_t attr;

	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, STACK_SIZE);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	int ret = pthread_create(&tid, &attr, work, poll ? &running : NULL);
	pthread_attr_destroy(&attr);
	return ret;
}

int telephony_toolkit_poll(void) {
	int wait = -1;

	pthread_mutex_lock(&lock);
	if (!running) {
		int64_t left = next_ms - now_ms();
		bool wanted = every_ms && siegsm_stk_ready();
		polling = wanted && left <= 0;
		if (siegsm_stk_due() || polling) {
			running = true;
			if (start(polling)) {
				running = false;
				wait = RETRY_MS;
			}
		} else if (wanted) {
			wait = (int)left;
		}
	}
	pthread_mutex_unlock(&lock);
	return wait;
}

struct siegsm_menu *telephony_toolkit_menu(void) {
	pthread_mutex_lock(&lock);
	struct siegsm_menu *copy = menu ? malloc(sizeof(*copy)) : NULL;
	if (copy)
		*copy = *menu;
	pthread_mutex_unlock(&lock);
	return copy;
}

const struct siegsm_stk_app *telephony_toolkit_take(void) {
	pthread_mutex_lock(&card);
	return &app;
}

void telephony_toolkit_give(void) {
	pthread_mutex_unlock(&card);
	/* What the card asked for meanwhile. */
	telephony_status_wake();
}
