/* SPDX-License-Identifier: MIT */
/*
 * The VM as the "javavm" library of the j2me package (FW89_JAVA_PACKAGE, D131): javad stays in
 * the image and opens the library from the apps store for each run, so that the store can write
 * while no MIDlet runs. These are the VM's calls javad makes (java_internal.h); the run's own
 * threads end inside vm_run. A run whose VM failed fatally may leave a thread of its own behind:
 * the library then stays open until the phone restarts.
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>

#include "java/java.h"
#include "java_internal.h"

#define LIBRARY "javavm"

enum { F_RUN, F_STOP, F_SHOWN, F_EVENT, F_EXIT, F_EXIT_ASKED, F_LAST_MS, F_COUNT };

static const char *const names[F_COUNT] = {"vm_run", "vm_stop", "vm_shown", "midp_event_post",
        "midp_exit_post", "midp_exit_requested", "vm_last_ms"};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static void *fn[F_COUNT];
static const void *handle;
static bool held, shown, kept;
static bool stop_asked, exit_asked, covered; /* while the library was not open yet */

uint32_t vm_last_ms;

int vm_run(struct bus *bus, const char *path, const char *main) {
	pthread_mutex_lock(&lock);
	int ret = held ? 0 : !java_library ? -ENOPKG : java_library->open(LIBRARY, names, F_COUNT, fn, &handle);
	if (ret == 0 && !held) {
		held = true;
		((void (*)(bool))fn[F_SHOWN])(shown);
	}
	if (ret == 0 && stop_asked)
		((void (*)(void))fn[F_STOP])();
	if (ret == 0 && covered) {
		static const struct midp_event ev = {.type = MIDP_EV_FRONT, .b = -1};
		((void (*)(const struct midp_event *))fn[F_EVENT])(&ev);
	}
	if (ret == 0 && exit_asked)
		((void (*)(void))fn[F_EXIT])();
	pthread_mutex_unlock(&lock);
	if (ret) {
		printf("javad: no Java VM (%d)\n", ret);
		vm_last_ms = 0;
		return ret;
	}
	int code = ((int (*)(struct bus *, const char *, const char *))fn[F_RUN])(bus, path, main);
	pthread_mutex_lock(&lock);
	vm_last_ms = *(const uint32_t *)fn[F_LAST_MS];
	if (code == -EIO && !kept) {
		kept = true;
		printf("javad: the VM failed: it stays loaded until the phone restarts\n");
	}
	if (!kept) {
		held = false;
		java_library->close(handle);
	}
	pthread_mutex_unlock(&lock);
	return code;
}

void vm_prepare(void) {
	pthread_mutex_lock(&lock);
	stop_asked = exit_asked = covered = false;
	pthread_mutex_unlock(&lock);
}

void vm_stop(void) {
	pthread_mutex_lock(&lock);
	if (held)
		((void (*)(void))fn[F_STOP])();
	else
		stop_asked = true;
	pthread_mutex_unlock(&lock);
}

void vm_shown(bool on) {
	pthread_mutex_lock(&lock);
	shown = on;
	if (held)
		((void (*)(bool))fn[F_SHOWN])(on);
	pthread_mutex_unlock(&lock);
}

void midp_event_post(const struct midp_event *ev) {
	pthread_mutex_lock(&lock);
	if (held)
		((void (*)(const struct midp_event *))fn[F_EVENT])(ev);
	else if (ev->type == MIDP_EV_FRONT)
		covered = !ev->a;
	pthread_mutex_unlock(&lock);
}

void midp_exit_post(void) {
	pthread_mutex_lock(&lock);
	if (held)
		((void (*)(void))fn[F_EXIT])();
	else
		exit_asked = true;
	pthread_mutex_unlock(&lock);
}

bool midp_exit_requested(void) {
	pthread_mutex_lock(&lock);
	bool asked = held ? ((bool (*)(void))fn[F_EXIT_ASKED])() : exit_asked;
	pthread_mutex_unlock(&lock);
	return asked;
}
