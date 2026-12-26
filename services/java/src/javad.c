/* SPDX-License-Identifier: MIT */
/*
 * javad (java/java.h): one VM at a time on a thread of its own, driven by the bus.
 */
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "bus/bus.h"
#include "java/java.h"
#include "safefile/safefile.h"
#include "java_internal.h"
#include "vm_heap.h"

#define VM_STACK_BYTES   LOOP_STACK_BYTES /* the VM has a thread of its own (vm.c): this one waits */
#define LOOP_STACK_BYTES (16u * 1024u)
#define STOP_POLL_MS     50

static struct bus *bus;
static struct java_status status;
static atomic_bool running;
static bool front = true; /* JAVA_REQ_FRONT */
static bool midlet; /* the running suite is a MIDlet: it ends through its event loop */
static char jar[JAVA_PATH_MAX + 1];
static char main_class[16];
static pthread_t vm_thread;
static pthread_t loop_thread;
static atomic_bool quit; /* javad_stop(): the loop ends on the message that wakes it */
/* status and running change together under it: the VM's thread ends a run while javad's marks
   it stuck. */
static pthread_mutex_t ended_lock = PTHREAD_MUTEX_INITIALIZER;
/* The VM's thread still uses the bus after its run has ended, to say so: the endpoint is closed
   only once it is gone. Under ended_lock. */
static bool vm_alive;
static pthread_cond_t vm_gone = PTHREAD_COND_INITIALIZER;

/* A stop in progress (JAVA_REQ_STOP): the MIDlet is asked to end, then the VM is stopped, then
   the run is reported stuck. javad's loop goes on answering meanwhile; the requests are
   answered when the run has ended, or when it is found stuck. */
enum stop_phase { STOP_NONE, STOP_ASKED, STOP_FORCED, STOP_STUCK };
#define STOP_WAITERS 4
static struct {
	enum stop_phase phase;
	long long since; /* ms of the monotonic clock: the request */
	long long until; /* the end of the phase */
	struct bus_msg waiters[STOP_WAITERS];
	unsigned count;
} stopping;

#ifdef __NuttX__
/* The free memory and the largest hole while a block of BYTES is held. */
static struct java_heap_room heap_probe(size_t bytes) {
	void *block = malloc(bytes);
	if (!block)
		return (struct java_heap_room){0};
	struct mallinfo mi = mallinfo();
	free(block);
	return (struct java_heap_room){.free_bytes = mi.fordblks, .largest = mi.mxordblk};
}

size_t java_midp_heap_bytes(void) {
	return java_heap_capacity(0, heap_probe);
}
#endif

struct bus *javad_bus(void) {
	return bus;
}

void java_output_notify(struct bus *b) {
	if (java_output_pending())
		bus_publish(b, BUS_TOPIC_JAVA, JAVA_EVT_OUTPUT, NULL, 0);
}

void java_frame_announce(void) {
	if (java_frame_due() && bus_publish(bus, BUS_TOPIC_JAVA, JAVA_EVT_FRAME, NULL, 0) <= 0)
		java_frame_announced();
}

static void publish_state(void) {
	bus_publish(bus, BUS_TOPIC_JAVA, JAVA_EVT_STATE, &status, sizeof(status));
}

static long long now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void *vm_main(void *arg) {
	(void)arg;
	int code = vm_run(bus, jar, main_class);
	java_frame_ended();
	pthread_mutex_lock(&ended_lock);
	status.ms = vm_last_ms;
	status.code = (int16_t)code;
	status.state = code < 0 ? JAVA_FAILED : JAVA_EXITED;
	running = false;
	java_run_jar_set("");
	pthread_mutex_unlock(&ended_lock);
	printf("javad: %s %s%s %s %d in %lu ms\n", jar, midlet ? "MIDlet " : "", main_class,
	        code < 0 ? "failed" : "exited", code, (unsigned long)status.ms);
	fflush(stdout);
	publish_state();
	pthread_mutex_lock(&ended_lock);
	vm_alive = false;
	pthread_cond_signal(&vm_gone);
	pthread_mutex_unlock(&ended_lock);
	return NULL;
}

/* A stop reply can precede the final event. Keep the worker's status, jar and bus
 * intact until it has finished publishing, including across immediate relaunch. */
static void wait_for_worker(void) {
	pthread_mutex_lock(&ended_lock);
	while (vm_alive)
		pthread_cond_wait(&vm_gone, &ended_lock);
	pthread_mutex_unlock(&ended_lock);
}

static void stop_answer(int ret) {
	for (unsigned i = 0; i < stopping.count; i++)
		bus_reply(bus, &stopping.waiters[i], ret, NULL, 0);
	stopping.count = 0;
}

/* The stop's next step, when its phase is over: javad's loop calls it after every message and
   at least every STOP_POLL_MS while a stop is in progress. */
static void stop_progress(void) {
	if (stopping.phase == STOP_NONE)
		return;
	if (!running) {
		printf("javad: stopped in %lld ms\n", now_ms() - stopping.since);
		fflush(stdout);
		stop_answer(0);
		stopping.phase = STOP_NONE;
		return;
	}
	if (now_ms() < stopping.until)
		return;
	if (stopping.phase == STOP_ASKED) {
		/* destroyApp() did not end it: the VM stops at its next time slice. */
		printf("javad: the MIDlet did not end in %d ms, stopping the VM\n", JAVA_MIDLET_STOP_MS);
		fflush(stdout);
		vm_stop();
		stopping.phase = STOP_FORCED;
		stopping.until = now_ms() + JAVA_VM_STOP_MS;
	} else if (stopping.phase == STOP_FORCED) {
		bool stuck = false;
		pthread_mutex_lock(&ended_lock);
		if (running) {
			status.state = JAVA_STUCK;
			publish_state();
			stuck = true;
		}
		pthread_mutex_unlock(&ended_lock);
		if (!stuck)
			return;
		stopping.phase = STOP_STUCK;
		printf("javad: %s does not stop: no run until it ends\n", jar);
		fflush(stdout);
		stop_answer(-ETIMEDOUT);
	}
}

/* JAVA_REQ_STOP: answered once the run has ended (stop_progress). */
static void stop_request(const struct bus_msg *m) {
	if (stopping.phase == STOP_STUCK) {
		bus_reply(bus, m, -ETIMEDOUT, NULL, 0);
		return;
	}
	if (stopping.count == STOP_WAITERS) {
		bus_reply(bus, m, -EBUSY, NULL, 0);
		return;
	}
	stopping.waiters[stopping.count++] = *m;
	if (stopping.phase != STOP_NONE)
		return;
	stopping.since = now_ms();
	if (midlet && !midp_exit_requested()) {
		/* The MIDlet ends through destroyApp(); the VM stops if it does not. */
		midp_exit_post();
		stopping.phase = STOP_ASKED;
		stopping.until = now_ms() + JAVA_MIDLET_STOP_MS;
	} else {
		vm_stop();
		stopping.phase = STOP_FORCED;
		stopping.until = now_ms() + JAVA_VM_STOP_MS;
	}
}

static void reply(struct bus *b, const struct bus_msg *req, int ret,
        const struct java_status *st) {
	bus_reply(b, req, ret, st, st ? sizeof(*st) : 0);
}

static bool text(const char *s, size_t n) {
	return memchr(s, 0, n) != NULL;
}

static void front_post(void) {
	const struct midp_event ev = {.type = MIDP_EV_FRONT, .a = front, .b = -1};
	midp_event_post(&ev);
}

static void handle(struct bus *b, const struct bus_msg *m, size_t size) {
	struct java_req req;
	int ret;

	switch (m->h.type) {
		case JAVA_REQ_RUN: {
			if (size < sizeof(req)) {
				reply(b, m, -EINVAL, NULL);
				return;
			}
			memcpy(&req, m->data, sizeof(req));
			char path[JAVA_PATH_MAX + 1];
			if (!req.path[0] || !text(req.path, sizeof(req.path)) ||
			        !text(req.main, sizeof(req.main))) {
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
				pthread_mutex_lock(&ended_lock);
				reply(b, m, -EBUSY, &status);
				pthread_mutex_unlock(&ended_lock);
				return;
			}
			wait_for_worker();
			/* A stop of the run before is over now: its escalation must not reach this one. */
			stop_progress();
			/* Reserve the run before preparing its frame. A queued RUN and a
			   simultaneous javad_stop() must never both succeed. */
			pthread_mutex_lock(&ended_lock);
			if (quit) {
				pthread_mutex_unlock(&ended_lock);
				reply(b, m, -ECANCELED, NULL);
				return;
			}
			running = true;
			pthread_mutex_unlock(&ended_lock);
			/* A run starts empty even if the previous view is still open. */
			java_frame_reset();
			/* A MIDlet's record stores go under JAVA_RMS_DIR; nothing else makes it (the
			 * MIDP classes are on /rom, D68), and a RAM boot's /data starts without it. */
			if (is_midlet) {
				safefile_mkdirs(JAVA_RMS_DIR);
				(void)java_frame_prepare();
			}
			strcpy(jar, path);
			java_run_jar_set(path);
			strcpy(main_class, req.main);
			midlet = is_midlet;
			/* Before the reply: a JAVA_REQ_SHOWN the starter sends after it is not undone. */
			vm_shown(true);
			vm_prepare();
			if (!front)
				front_post();
			/* The run is RUNNING before its thread exists: the VM draws and prints at
			 * once, and a reader of the status (the Java app, on its first event)
			 * must not get the state of the run before. */
			/* Even a VM which exits immediately must publish EXITED after RUNNING. */
			pthread_mutex_lock(&ended_lock);
			vm_alive = true;
			status.state = JAVA_RUNNING;
			status.code = 0;
			status.ms = 0;
			pthread_attr_t attr;
			pthread_attr_init(&attr);
			pthread_attr_setstacksize(&attr, VM_STACK_BYTES);
			ret = pthread_create(&vm_thread, &attr, vm_main, NULL);
			pthread_attr_destroy(&attr);
			if (ret != 0) {
				java_frame_ended();
				vm_alive = false;
				running = false;
				java_run_jar_set("");
				status.state = JAVA_FAILED;
				pthread_mutex_unlock(&ended_lock);
				reply(b, m, -ret, &status);
				return;
			}
			pthread_detach(vm_thread);
			reply(b, m, 0, &status);
			publish_state();
			pthread_mutex_unlock(&ended_lock);
			return;
		}
		case JAVA_REQ_STOP:
			if (!running) {
				reply(b, m, -EINVAL, &status);
				return;
			}
			stop_request(m);
			return;
		case JAVA_REQ_KEY: {
			/* A key of the MIDlet's screen: its event loop takes it. */
			struct java_key key;
			if (m->h.kind == BUS_K_REQUEST || m->h.kind == BUS_K_CALL)
				return;
			if (size < sizeof(key))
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
			pthread_mutex_lock(&ended_lock);
			reply(b, m, 0, &status);
			pthread_mutex_unlock(&ended_lock);
			return;
		case JAVA_REQ_SHOWN: {
			struct java_shown shown;
			if (m->h.kind == BUS_K_REQUEST || m->h.kind == BUS_K_CALL)
				return;
			if (size < sizeof(shown))
				return;
			memcpy(&shown, m->data, sizeof(shown));
			vm_shown(shown.shown != 0);
			printf("javad: %s\n", shown.shown ? "shown" : "hidden");
			fflush(stdout);
			return;
		}
		case JAVA_REQ_FRONT: {
			struct java_shown shown;
			if (m->h.kind == BUS_K_REQUEST || m->h.kind == BUS_K_CALL)
				return;
			if (size < sizeof(shown))
				return;
			memcpy(&shown, m->data, sizeof(shown));
			front = shown.shown != 0;
			if (running && midlet)
				front_post();
			return;
		}
		default:
			if (m->h.kind == BUS_K_REQUEST || m->h.kind == BUS_K_CALL)
				reply(b, m, -ENOSYS, NULL);
	}
}

/* The folder games go into (JAVA_DIR), made at the first boot (or after the phone's drives were
   erased) so that it shows in Files; a mounted /data is the condition, not a pseudo directory. */
static void make_folders(void) {
	struct stat st;
	if (stat("/data", &st) != 0 || !S_ISDIR(st.st_mode) || stat(JAVA_DIR, &st) == 0)
		return;
	int ret = mkdir(JAVA_DIR, 0755) == 0 ? 0 : -errno;
	printf("javad: made " JAVA_DIR " %d\n", ret);
}

static void *loop(void *arg) {
	(void)arg;
	struct bus_msg m;
	make_folders();
	printf("javad: " JAVA_DIR "\n");
	fflush(stdout);
	for (;;) {
		int n = bus_recv(bus, &m, stopping.phase == STOP_NONE ? BUS_FOREVER : STOP_POLL_MS);
		if (n >= 0) {
			/* Only javad_stop()'s own message ends the loop: quit may be set while the loop
			   is still on a message before it, and javad_stop() then sends through bus. */
			if (quit && m.h.sender == BUS_EP_JAVA && m.h.type == JAVA_REQ_KEY)
				break;
			handle(bus, &m, (size_t)n);
		}
		stop_progress();
	}
	wait_for_worker();
	return NULL;
}

/* Called by services/init before the UI; returns 0 or -errno. */
int javad_start(void) {
	pthread_attr_t attr;

	pthread_mutex_lock(&ended_lock);
	if (bus) {
		pthread_mutex_unlock(&ended_lock);
		return -EALREADY;
	}
	/* A successful start means the UI can send requests immediately. */
	bus = bus_open(BUS_EP_JAVA, BUS_DEPTH_DEFAULT);
	if (!bus) {
		int err = errno;
		pthread_mutex_unlock(&ended_lock);
		return -err;
	}
	quit = false;
	status = (struct java_status){.state = JAVA_IDLE};
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, LOOP_STACK_BYTES);
	int ret = pthread_create(&loop_thread, &attr, loop, NULL);
	pthread_attr_destroy(&attr);
	if (ret) {
		bus_close(bus);
		bus = NULL;
	}
	pthread_mutex_unlock(&ended_lock);
	return -ret;
}

int javad_stop(void) {
	struct java_key none = {0};

	pthread_mutex_lock(&ended_lock);
	if (!bus || running || quit) {
		int err = bus ? -EBUSY : -ENOENT;
		pthread_mutex_unlock(&ended_lock);
		return err;
	}
	quit = true;
	/* A key without a type, from javad's own endpoint: the loop ends on it. */
	int ret = bus_send(bus, BUS_EP_JAVA, JAVA_REQ_KEY, &none, sizeof(none));
	if (ret < 0)
		quit = false;
	pthread_mutex_unlock(&ended_lock);
	if (ret < 0)
		return ret;
	pthread_join(loop_thread, NULL);
	pthread_mutex_lock(&ended_lock);
	bus_close(bus);
	bus = NULL;
	pthread_mutex_unlock(&ended_lock);
	return 0;
}
