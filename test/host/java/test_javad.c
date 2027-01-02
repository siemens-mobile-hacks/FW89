/* SPDX-License-Identifier: MIT */
/*
 * javad's JAVA_REQ_STOP on the host (services/java/src/javad.c with lib/bus): a MIDlet that ends
 * when asked is answered at once, not after JAVA_MIDLET_STOP_MS. The VM is a stub that ends on
 * midp_exit_post(); the wrapped pthread_mutex_unlock holds the VM's thread right after it lets
 * go of a lock, so a waiter that is woken before the run is marked ended sees it still running.
 * JAVA_REQ_SHOWN reaches the VM host's floor (vm_shown), and every run starts shown. The MIDlet
 * hears of it and of JAVA_REQ_FRONT as one.
 */
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "bus/bus.h"
#include "java/java.h"
#include "java_internal.h"
#include "../lib/check.h"

int javad_start(void);
int javad_stop(void);

uint32_t vm_last_ms;
static sem_t vm_end;
static bool exit_asked, stopped;
static _Thread_local bool vm_thread;

int vm_run(struct bus *b, const char *path, const char *main) {
	(void)b, (void)path, (void)main;
	vm_thread = true;
	sem_wait(&vm_end);
	return 0;
}

static int fronts, front_last = -1;

static int shown_calls;
static bool shown_last = true;
static bool front_before_hidden; /* hidden: the MIDlet's event was there already */

void vm_shown(bool shown) {
	if (!shown)
		front_before_hidden = front_last == 0;
	shown_calls++;
	shown_last = shown;
}

void vm_prepare(void) {
}

void vm_stop(void) {
	stopped = true;
	sem_post(&vm_end);
}

void midp_exit_post(void) {
	exit_asked = true;
	sem_post(&vm_end);
}

void midp_event_post(const struct midp_event *ev) {
	if (ev->type == MIDP_EV_FRONT) {
		fronts++;
		front_last = ev->a;
	}
}

bool midp_exit_requested(void) {
	return exit_asked;
}

static bool announced;
bool java_frame_due(void) {
	bool due = !announced;
	announced = true;
	return due;
}
void java_frame_announced(void) {
	announced = false;
}
void java_frame_reset(void) {
	announced = false;
}

int java_frame_prepare(void) {
	return 0;
}

void java_frame_ended(void) {
}

bool java_output_pending(void) {
	return false;
}

int __real_access(const char *path, int mode);
int __wrap_access(const char *path, int mode) {
	(void)path, (void)mode;
	return 0; /* the jar and the MIDP classes are there */
}

static void sleep_ms(long ms) {
	struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
	nanosleep(&ts, NULL);
}

int __real_pthread_mutex_unlock(pthread_mutex_t *m);
int __wrap_pthread_mutex_unlock(pthread_mutex_t *m) {
	int r = __real_pthread_mutex_unlock(m);
	if (vm_thread)
		sleep_ms(200);
	return r;
}

static long now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* The queues in /dev/mqueue whose names start with prefix (0 where it is not mounted). */
static int left_queues(const char *prefix) {
	DIR *d = opendir("/dev/mqueue");
	struct dirent *e;
	int n = 0;

	if (!d)
		return 0;
	while ((e = readdir(d)) != NULL)
		if (strncmp(e->d_name, prefix, strlen(prefix)) == 0)
			n++;
	closedir(d);
	return n;
}

static bool opens(const char *url, const char *as) {
	char out[JAVA_PATH_MAX + 1] = "";
	return java_link_set(url) == 0 && java_link_take(out, sizeof(out)) && !strcmp(out, as) &&
	       !java_link_take(out, sizeof(out));
}

static void links(void) {
	char out[JAVA_PATH_MAX + 1], longest[JAVA_PATH_MAX + 2];
	CHECK(opens("tel:+7 (495) 555-01-00;ext=1", "tel:+74955550100"));
	CHECK(opens("TEL:*100#", "tel:*100#"));
	CHECK(opens("tel:5550100p12", "tel:5550100p12"));
	CHECK_INT(java_link_set("tel:"), -EINVAL);
	CHECK_INT(java_link_set("tel:12x"), -EINVAL);
	CHECK_INT(java_link_set("tel:1+2"), -EINVAL);
	CHECK_INT(java_link_set("http://a.b/"), -EINVAL); /* no browser */
	java_locale_set((struct java_locale){.browser = true});
	CHECK(opens("http://a.b/?c=d", "http://a.b/?c=d") && opens("HTTPS://a.b", "HTTPS://a.b"));
	CHECK_INT(java_link_set("http://"), -EINVAL);
	CHECK_INT(java_link_set("http://a b/"), -EINVAL);
	CHECK_INT(java_link_set("file:///data/x"), -EINVAL);
	CHECK_INT(java_link_set("sms:5550100"), -EINVAL);
	memset(longest, 'a', sizeof(longest) - 1);
	memcpy(longest, "http://", 7);
	longest[sizeof(longest) - 1] = 0;
	CHECK_INT(java_link_set(longest), -EINVAL);
	/* Another run doesn't get what the last one asked for. */
	CHECK_INT(java_link_set("tel:1"), 0);
	java_run_jar_set("/data/Java/a.jar");
	CHECK(!java_link_take(out, sizeof(out)));
	CHECK_INT(java_link_set("tel:2"), 0);
	java_run_jar_set("");
	CHECK(java_link_take(out, sizeof(out)));
}

int main(void) {
	char prefix[24];
	struct bus_msg reply;
	struct java_req req;

	snprintf(prefix, sizeof(prefix), "/fw89j%d.", (int)getpid());
	CHECK_INT(bus_set_prefix(prefix), 0);
	sem_init(&vm_end, 0, 0);
	/* Success means the endpoint is ready. An occupied endpoint must fail
	   synchronously, without a worker which can overwrite the real bus. */
	struct bus *owner = bus_open(BUS_EP_JAVA, 0);
	CHECK(owner != NULL);
	CHECK_INT(javad_start(), -EBUSY);
	bus_close(owner);
	CHECK_INT(javad_start(), 0);
	CHECK_INT(javad_start(), -EALREADY);
	struct bus *b = bus_open(BUS_EP_TEST0, 0);
	CHECK(b != NULL);
	if (!b)
		return check_result("test_javad");
	CHECK_INT(bus_call(b, BUS_EP_JAVA, JAVA_REQ_STATUS, NULL, 0, &reply, 2000),
	        sizeof(struct java_status));

	CHECK_INT(bus_call(b, BUS_EP_JAVA, JAVA_REQ_RUN, NULL, 0, &reply, 2000), 0);
	CHECK_INT(reply.h.status, -EINVAL);
	CHECK_INT(bus_send(b, BUS_EP_JAVA, JAVA_REQ_SHOWN, NULL, 0), 0);

	/* An overlapping caller can retry after the first one times out. A late request and
	 * its cleanup must leave the retry's path alone. A run by name leaves it staged too. */
	struct java_req expired = {0}, retry = {0};
	static const char retry_jar[] = "/card/Games/retry.jar";
	CHECK_INT(java_run_path_set("/card/Games/expired.jar", &expired), 0);
	CHECK_INT(java_run_path_set(retry_jar, &retry), -EBUSY);
	java_run_path_clear(expired.path);
	CHECK_INT(java_run_path_set(retry_jar, &retry), 0);
	CHECK_INT(bus_call(b, BUS_EP_JAVA, JAVA_REQ_RUN, &expired, sizeof(expired), &reply, 2000), 0);
	CHECK_INT(reply.h.status, -EINVAL);
	java_run_path_clear(expired.path);

	/* Hidden before a run: the run starts shown all the same. A status call after a send
	   makes sure javad has taken it (one queue, in order). */
	struct java_shown hide = {.shown = 0};
	CHECK_INT(bus_send(b, BUS_EP_JAVA, JAVA_REQ_SHOWN, &hide, sizeof(hide)), 0);
	(void)bus_call(b, BUS_EP_JAVA, JAVA_REQ_STATUS, NULL, 0, &reply, 2000);
	CHECK(shown_calls == 1 && !shown_last);
	memset(&req, 0, sizeof(req));
	strcpy(req.path, "x.jar");
	int n = bus_call(b, BUS_EP_JAVA, JAVA_REQ_RUN, &req, sizeof(req), &reply, 2000);
	CHECK(n >= 0 && reply.h.status == 0);
	CHECK(shown_calls == 2 && shown_last);
	CHECK_INT(javad_stop(), -EBUSY);
	CHECK_INT(bus_send(b, BUS_EP_JAVA, JAVA_REQ_SHOWN, &hide, sizeof(hide)), 0);
	(void)bus_call(b, BUS_EP_JAVA, JAVA_REQ_STATUS, NULL, 0, &reply, 2000);
	CHECK(shown_calls == 3 && !shown_last);
	CHECK(fronts == 1 && front_last == 0 && front_before_hidden);
	/* The app manager's own message, a tick later, tells the MIDlet nothing new. */
	CHECK_INT(bus_send(b, BUS_EP_JAVA, JAVA_REQ_FRONT, &hide, sizeof(hide)), 0);
	(void)bus_call(b, BUS_EP_JAVA, JAVA_REQ_STATUS, NULL, 0, &reply, 2000);
	CHECK_INT(fronts, 1);
	struct java_shown show = {.shown = 1};
	CHECK_INT(bus_send(b, BUS_EP_JAVA, JAVA_REQ_SHOWN, &show, sizeof(show)), 0);
	(void)bus_call(b, BUS_EP_JAVA, JAVA_REQ_STATUS, NULL, 0, &reply, 2000);
	CHECK(shown_calls == 4 && shown_last);
	CHECK_INT(fronts, 1);
	CHECK_INT(bus_send(b, BUS_EP_JAVA, JAVA_REQ_FRONT, &show, sizeof(show)), 0);
	(void)bus_call(b, BUS_EP_JAVA, JAVA_REQ_STATUS, NULL, 0, &reply, 2000);
	CHECK(fronts == 2 && front_last == 1);
	/* Away and back between two of its ticks: it sends nothing. */
	CHECK_INT(bus_send(b, BUS_EP_JAVA, JAVA_REQ_SHOWN, &hide, sizeof(hide)), 0);
	CHECK_INT(bus_send(b, BUS_EP_JAVA, JAVA_REQ_SHOWN, &show, sizeof(show)), 0);
	(void)bus_call(b, BUS_EP_JAVA, JAVA_REQ_STATUS, NULL, 0, &reply, 2000);
	CHECK(fronts == 4 && front_last == 1);
	fronts = 0;
	/* The MIDlet hears that it is covered, and when it is seen again. */
	CHECK_INT(bus_send(b, BUS_EP_JAVA, JAVA_REQ_FRONT, &hide, sizeof(hide)), 0);
	(void)bus_call(b, BUS_EP_JAVA, JAVA_REQ_STATUS, NULL, 0, &reply, 2000);
	CHECK(fronts == 1 && front_last == 0);
	CHECK_INT(bus_send(b, BUS_EP_JAVA, JAVA_REQ_FRONT, &show, sizeof(show)), 0);
	(void)bus_call(b, BUS_EP_JAVA, JAVA_REQ_STATUS, NULL, 0, &reply, 2000);
	CHECK(fronts == 2 && front_last == 1);

	CHECK_INT(bus_subscribe(b, BUS_TOPIC_JAVA), 0);
	/* However many frames a game draws, one event waits until the UI has taken it. */
	for (int i = 0; i < 20; i++)
		java_frame_announce();
	CHECK_INT(bus_pending(b), 1);
	CHECK_INT(bus_recv(b, &reply, 0), 0);
	CHECK_INT(reply.h.type, JAVA_EVT_FRAME);
	java_frame_announced();
	java_frame_announce();
	java_frame_announce();
	CHECK_INT(bus_pending(b), 1);
	CHECK_INT(bus_recv(b, &reply, 0), 0);
	java_frame_announced();
	/* One that found the queue full is not waited for. */
	for (int i = 0; i < BUS_DEPTH_DEFAULT; i++)
		CHECK_INT(bus_send(b, BUS_EP_TEST0, JAVA_REQ_KEY, NULL, 0), 0);
	java_frame_announce();
	while (bus_recv(b, &reply, 0) >= 0)
		CHECK_INT(reply.h.type, JAVA_REQ_KEY);
	java_frame_announce();
	CHECK_INT(bus_recv(b, &reply, 0), 0);
	CHECK_INT(reply.h.type, JAVA_EVT_FRAME);
	java_frame_announced();

	long t0 = now_ms();
	n = bus_call(b, BUS_EP_JAVA, JAVA_REQ_STOP, NULL, 0, &reply, 5000);
	long took = now_ms() - t0;
	CHECK(n >= 0 && reply.h.status == 0);
	CHECK(exit_asked);
	CHECK(!stopped);
	if (took >= 1000)
		fprintf(stderr, "stop took %ld ms (the MIDlet ended at once)\n", took);
	CHECK(took < 1000);

	n = bus_call(b, BUS_EP_JAVA, JAVA_REQ_STATUS, NULL, 0, &reply, 2000);
	struct java_status st;
	memcpy(&st, reply.data, sizeof(st));
	CHECK(n >= 0 && st.state == JAVA_EXITED);

	/* Restart as soon as the stop reply arrives, while the previous worker can still
	 * be publishing its final state. Its EXITED must precede the next RUNNING. */
	exit_asked = false;
	n = bus_call(b, BUS_EP_JAVA, JAVA_REQ_RUN, &retry, sizeof(retry), &reply, 3000);
	CHECK(n >= 0 && reply.h.status == 0);
	char path[JAVA_PATH_MAX + 1] = "";
	CHECK(java_run_jar_get(path, sizeof(path)));
	CHECK_STR(path, retry_jar);
	CHECK(!java_run_path_take(retry.path, path, sizeof(path)));
	CHECK_INT(bus_recv(b, &reply, 2000), sizeof(st));
	memcpy(&st, reply.data, sizeof(st));
	CHECK_INT(st.state, JAVA_EXITED);
	CHECK_INT(bus_recv(b, &reply, 2000), sizeof(st));
	memcpy(&st, reply.data, sizeof(st));
	CHECK_INT(st.state, JAVA_RUNNING);
	n = bus_call(b, BUS_EP_JAVA, JAVA_REQ_STOP, NULL, 0, &reply, 5000);
	CHECK(n >= 0 && reply.h.status == 0);
	links();
	bus_close(b);
	/* Its queues go with it: none of this test's are left in /dev/mqueue. */
	CHECK_INT(javad_stop(), 0);
	CHECK_INT(javad_start(), 0);
	CHECK_INT(javad_stop(), 0);
	CHECK_INT(javad_stop(), -ENOENT);
	CHECK_INT(left_queues(prefix + 1), 0);
	return check_result("test_javad");
}
