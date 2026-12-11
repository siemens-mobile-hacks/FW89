/* SPDX-License-Identifier: MIT */
/*
 * javad (java/java.h): one VM at a time on a thread of its own, driven by the bus.
 */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "bus/bus.h"
#include "java/java.h"
#include "java_internal.h"

#define VM_STACK_BYTES   LOOP_STACK_BYTES /* the VM has a thread of its own (vm.c): this one waits */
#define LOOP_STACK_BYTES (16u * 1024u)

static struct bus *bus;
static struct java_status status;
static volatile bool running;
static bool midlet; /* the running suite is a MIDlet: it ends through its event loop */
static char jar[JAVA_PATH_MAX + 1];
static char main_class[16];
static pthread_t vm_thread;
static pthread_cond_t ended = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t ended_lock = PTHREAD_MUTEX_INITIALIZER;

struct bus *javad_bus(void) {
	return bus;
}

void java_output_notify(struct bus *b) {
	if (java_output_pending())
		bus_publish(b, BUS_TOPIC_JAVA, JAVA_EVT_OUTPUT, NULL, 0);
}

static void publish_state(void) {
	bus_publish(bus, BUS_TOPIC_JAVA, JAVA_EVT_STATE, &status, sizeof(status));
}

/* Lets JAVA_REQ_STOP wait for a MIDlet that is ending: running goes false under the lock, or the
   waiter, woken while it is still true, would wait again until its timeout. */
static void finished(void) {
	pthread_mutex_lock(&ended_lock);
	running = false;
	pthread_cond_broadcast(&ended);
	pthread_mutex_unlock(&ended_lock);
}

static void *vm_main(void *arg) {
	(void)arg;
	int code = vm_run(bus, jar, main_class);
	status.ms = vm_last_ms;
	status.code = (int16_t)code;
	status.state = code < 0 ? JAVA_FAILED : JAVA_EXITED;
	finished();
	printf("javad: %s %s%s %s %d in %lu ms\n", jar, midlet ? "MIDlet " : "", main_class,
	        code < 0 ? "failed" : "exited", code, (unsigned long)status.ms);
	fflush(stdout);
	publish_state();
	return NULL;
}

static void reply(struct bus *b, const struct bus_msg *req, int ret,
        const struct java_status *st) {
	bus_reply(b, req, ret, st, st ? sizeof(*st) : 0);
}

static bool text(const char *s, size_t n) {
	return memchr(s, 0, n) != NULL;
}

static void handle(struct bus *b, const struct bus_msg *m) {
	struct java_req req;
	int ret;

	switch (m->h.type) {
		case JAVA_REQ_RUN: {
			memcpy(&req, m->data, sizeof(req));
			char path[JAVA_PATH_MAX + 1];
			if (!text(req.path, sizeof(req.path)) || !text(req.main, sizeof(req.main))) {
				reply(b, m, -EINVAL, NULL);
				return;
			}
			if (strcmp(req.path, JAVA_REQ_PATH) == 0) {
				/* A jar anywhere: its path was staged before the request (java/java.h). */
				if (!java_run_path_take(path, sizeof(path))) {
					reply(b, m, -EINVAL, NULL);
					return;
				}
			} else if (strchr(req.path, '/')) {
				reply(b, m, -EINVAL, NULL);
				return;
			} else {
				snprintf(path, sizeof(path), JAVA_DIR "/%s", req.path);
			}
			bool is_midlet = req.main[0] == 0;
			const char *missing = path;
			ret = access(path, R_OK);
			if (ret == 0 && is_midlet && (ret = access(JAVA_MIDP_JAR, R_OK)) != 0)
				missing = JAVA_MIDP_JAR;
			if (ret != 0) {
				/* The number: the target has no strerror table ("Unknown error 2"). */
				printf("javad: %s: errno %d\n", missing, errno);
				reply(b, m, -ENOENT, NULL);
				return;
			}
			if (running) {
				reply(b, m, -EBUSY, &status);
				return;
			}
			/* A run's screen starts empty: the buffer keeps the last frame of the run
			 * before only until now (no surface is made before a MIDlet's first one). */
			java_frame_reset();
			/* A MIDlet's record stores go under JAVA_RMS_DIR; nothing else makes it (the
			 * MIDP classes are on /rom, D68), and a RAM boot's /data starts without it. */
			if (is_midlet) {
				mkdir(JAVA_DIR, 0755);
				mkdir(JAVA_RMS_DIR, 0755);
			}
			strcpy(jar, path);
			strcpy(main_class, req.main);
			midlet = is_midlet;
			/* The run is RUNNING before its thread exists: the VM draws and prints at
			 * once, and a reader of the status (the Java app, on its first event)
			 * must not get the state of the run before. */
			running = true;
			status.state = JAVA_RUNNING;
			status.code = 0;
			status.ms = 0;
			pthread_attr_t attr;
			pthread_attr_init(&attr);
			pthread_attr_setstacksize(&attr, VM_STACK_BYTES);
			ret = pthread_create(&vm_thread, &attr, vm_main, NULL);
			pthread_attr_destroy(&attr);
			if (ret != 0) {
				running = false;
				status.state = JAVA_FAILED;
				reply(b, m, -ret, &status);
				return;
			}
			pthread_detach(vm_thread);
			reply(b, m, 0, &status);
			publish_state();
			return;
		}
		case JAVA_REQ_STOP:
			if (!running) {
				reply(b, m, -EINVAL, &status);
				return;
			}
			if (midlet && !midp_exit_requested()) {
				/* The MIDlet ends through destroyApp(); the VM stops if it does not. */
				midp_exit_post();
				struct timespec until;
				clock_gettime(CLOCK_REALTIME, &until);
				until.tv_sec += JAVA_MIDLET_STOP_MS / 1000;
				pthread_mutex_lock(&ended_lock);
				while (running) {
					if (pthread_cond_timedwait(&ended, &ended_lock, &until) ==
					        ETIMEDOUT)
						break;
				}
				pthread_mutex_unlock(&ended_lock);
			}
			if (running)
				vm_stop();
			reply(b, m, 0, NULL);
			return;
		case JAVA_REQ_KEY: {
			/* A key of the MIDlet's screen: its event loop takes it. */
			struct java_key key;
			if (m->h.kind == BUS_K_REQUEST || m->h.kind == BUS_K_CALL)
				return;
			memcpy(&key, m->data, sizeof(key));
			if (running && key.type) {
				/* b: the digit, 100 or 101 for * and # (the SDK's fw89_java_key puts
				 * them there), -1 for none: the MIDP key codes are the event loop's. */
				struct midp_event ev = {.type = key.type, .a = key.game,
				        .b = key.digit <= 101 ? key.digit : -1, .c = key.role};
				midp_event_post(&ev);
			}
			return;
		}
		case JAVA_REQ_STATUS:
			reply(b, m, 0, &status);
			return;
		default:
			if (m->h.kind == BUS_K_REQUEST || m->h.kind == BUS_K_CALL)
				reply(b, m, -ENOSYS, NULL);
	}
}

static void *loop(void *arg) {
	(void)arg;
	struct bus_msg m;
	bus = bus_open(BUS_EP_JAVA, BUS_DEPTH_DEFAULT);
	if (!bus) {
		printf("javad: no bus queue\n");
		return NULL;
	}
	printf("javad: " JAVA_DIR "\n");
	fflush(stdout);
	for (;;) {
		if (bus_recv(bus, &m, BUS_FOREVER) >= 0)
			handle(bus, &m);
	}
	return NULL;
}

/* Called by services/init before the UI; returns 0 or -errno. */
int javad_start(void) {
	pthread_t th;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, LOOP_STACK_BYTES);
	int ret = pthread_create(&th, &attr, loop, NULL);
	pthread_attr_destroy(&attr);
	if (ret != 0)
		return -ret;
	pthread_detach(th);
	return 0;
}
