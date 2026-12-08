/* SPDX-License-Identifier: MIT */
/*
 * javad (java/java.h): one VM at a time on a thread of its own, driven by the bus.
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "bus/bus.h"
#include "java/java.h"
#include "java_internal.h"

#define VM_STACK_BYTES   (256u * 1024u) /* the VM's native frames: C++ recursion */
#define LOOP_STACK_BYTES (16u * 1024u)

static struct bus *bus;
static struct java_status status;
static volatile bool running;
static char jar[40];
static char main_class[16];
static pthread_t vm_thread;

void java_output_notify(struct bus *b) {
	if (java_output_pending())
		bus_publish(b, BUS_TOPIC_JAVA, JAVA_EVT_OUTPUT, NULL, 0);
}

static void publish_state(void) {
	bus_publish(bus, BUS_TOPIC_JAVA, JAVA_EVT_STATE, &status, sizeof(status));
}

static void *vm_main(void *arg) {
	(void)arg;
	int code = vm_run(bus, jar, main_class);
	status.ms = vm_last_ms;
	status.code = (int16_t)code;
	status.state = code < 0 ? JAVA_FAILED : JAVA_EXITED;
	running = false;
	printf("javad: %s %s %s %d in %lu ms\n", jar, main_class,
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
		case JAVA_REQ_RUN:
			memcpy(&req, m->data, sizeof(req));
			if (!text(req.path, sizeof(req.path)) || !text(req.main, sizeof(req.main))) {
				reply(b, m, -EINVAL, NULL);
				return;
			}
			char path[64];
			snprintf(path, sizeof(path), JAVA_DIR "/%s", req.path);
			if (access(path, R_OK) != 0) {
				reply(b, m, -ENOENT, NULL);
				return;
			}
			if (running) {
				reply(b, m, -EBUSY, &status);
				return;
			}
			strcpy(jar, path);
			strcpy(main_class, req.main);
			pthread_attr_t attr;
			pthread_attr_init(&attr);
			pthread_attr_setstacksize(&attr, VM_STACK_BYTES);
			ret = pthread_create(&vm_thread, &attr, vm_main, NULL);
			pthread_attr_destroy(&attr);
			if (ret != 0) {
				reply(b, m, -ret, &status);
				return;
			}
			pthread_detach(vm_thread);
			running = true;
			status.state = JAVA_RUNNING;
			status.code = 0;
			status.ms = 0;
			reply(b, m, 0, &status);
			publish_state();
			return;
		case JAVA_REQ_STOP:
			if (!running) {
				reply(b, m, -EINVAL, &status);
				return;
			}
			vm_stop();
			reply(b, m, 0, NULL);
			return;
		case JAVA_REQ_STATUS:
			reply(b, m, 0, &status);
			return;
		default:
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
