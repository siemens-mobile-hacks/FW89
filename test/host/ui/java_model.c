/* SPDX-License-Identifier: MIT */
/*
 * Java on the host for test/ui/j2me-output.walk: the real javad with a model of the VM. The first
 * run prints a line and goes on until it is stopped, the second ends without printing, the third
 * prints while it runs and ends by itself, the fourth prints on when it is stopped, the fifth
 * nothing, the sixth more than the screen holds, the seventh and the eighth print and end by
 * themselves once a dialog is on the screen. A MIDlet fills the screen with one colour and
 * ends; links.jar asks for the dialler, then for the browser, and runs on until it is stopped,
 * as every one on the card does; missing.jar and /card/damaged.jar, which is empty, print a trace
 * and end without a picture. The UI's bus endpoint is opened here, and its events reach the apps at every tick, as
 * ui/port does on the phone.
 */
#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <semaphore.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "java/java.h"
#include "java_internal.h"
#include "sdk_port.h"
#include "ui/core.h"

int javad_start(void);

uint32_t vm_last_ms;
static sem_t stop;
static int runs;
static atomic_uint ticks; /* the UI's */
static atomic_bool asked; /* a dialog is on the screen */

/* Until the UI has taken in what the run did, however busy the PC is. */
static void seen_by_ui(void) {
	unsigned from = atomic_load(&ticks);
	for (int i = 0; i < 10000 && atomic_load(&ticks) - from < 5; i++)
		usleep(1000);
}

static void print(struct bus *b, const char *line) {
	java_output_write(line, strlen(line));
	java_output_notify(b);
}

/* The host has no /rom with the MIDP classes, and no card. */
int __real_access(const char *path, int mode);
int __wrap_access(const char *path, int mode);

int __wrap_access(const char *path, int mode) {
	return !strcmp(path, JAVA_MIDP_JAR) || !strncmp(path, "/card/", 6) ? 0 : __real_access(path, mode);
}

int __real_open(const char *path, int flags, ...);
int __wrap_open(const char *path, int flags, ...);

int __wrap_open(const char *path, int flags, ...) {
	va_list ap;
	va_start(ap, flags);
	int mode = flags & O_CREAT ? va_arg(ap, int) : 0;
	va_end(ap);
	return __real_open(strcmp(path, "/card/damaged.jar") ? path : "/dev/null", flags, mode);
}

static void draw(struct bus *b) {
	static int px[320 * 240];
	for (unsigned i = 0; i < sizeof(px) / sizeof(px[0]); i++)
		px[i] = 0xFF2060A0;
	java_frame_write(px, 320 * 240, 0, 240, 0, 0, 240, 320); /* clipped to the screen */
	bus_publish(b, BUS_TOPIC_JAVA, JAVA_EVT_FRAME, NULL, 0);
}

static void request(struct bus *b, const char *url) {
	if (java_link_set(url))
		abort();
	bus_publish(b, BUS_TOPIC_JAVA, JAVA_EVT_LINK, NULL, 0);
}

int vm_run(struct bus *b, const char *path, const char *main) {
	(void)main;
	if (strstr(path, "game.jar")) {
		draw(b);
		seen_by_ui();
		return 0;
	}
	if (strstr(path, "missing.jar") || strstr(path, "damaged.jar")) {
		print(b, "java.lang.ClassNotFoundException: Game\n\tat Midp.main(+12)\n");
		return 1;
	}
	if (strstr(path, "links.jar")) {
		struct java_locale l = java_locale_get();
		l.browser = true;
		java_locale_set(l);
		draw(b);
		request(b, "tel:+1 (555) 01-00;ext=7");
		while (!atomic_load(&asked))
			usleep(1000);
		request(b, "http://example.org/a/page/for/the/game?level=12&points=1200");
	}
	if (strstr(path, "links.jar") || !strncmp(path, "/card/", 6)) {
		draw(b);
		sem_wait(&stop);
		return -EINTR;
	}
	switch (++runs) {
	case 1:
		print(b, "a line of a running program\n");
		sem_wait(&stop);
		return -EINTR;
	case 2:
		return 0;
	case 4:
		print(b, "it is left at once\n");
		sem_wait(&stop);
		print(b, "a line after its screen has gone\n");
		return -EINTR;
	case 5:
		return 0;
	case 6:
		for (int i = 1; i <= 40; i++) {
			char line[32];
			snprintf(line, sizeof(line), "line %d\n", i);
			print(b, line);
		}
		print(b, "the last line, по-русски\n");
		return 0;
	case 7:
	case 8:
		print(b, "until it is asked about\n");
		for (int i = 0; i < 20000 && !atomic_load(&asked); i++)
			usleep(1000);
		return 0;
	default:
		print(b, "the only line\n");
		seen_by_ui();
		return 0;
	}
}

void vm_prepare(void) {
	while (sem_trywait(&stop) == 0)
		;
}

void vm_stop(void) {
	sem_post(&stop);
}

void vm_shown(bool on) {
	(void)on;
}

void midp_event_post(const struct midp_event *ev) {
	(void)ev;
}

void midp_exit_post(void) {
	sem_post(&stop);
}

bool midp_exit_requested(void) {
	return false;
}

static char prefix[32];

static void unlink_queues(void) {
	static const enum bus_endpoint eps[] = {BUS_EP_UI, BUS_EP_JAVA};
	char name[64];
	for (unsigned i = 0; i < 4; i++) {
		snprintf(name, sizeof(name), "%s%s%s", prefix, bus_endpoint_name(eps[i / 2]), i % 2 ? ".r" : "");
		mq_unlink(name);
	}
}

uint32_t __real_ui_core_tick(void);
uint32_t __wrap_ui_core_tick(void);
uint32_t __wrap_ui_core_tick(void) {
	struct bus_msg m;
	while (bus_recv(sdk_port_bus(), &m, 0) >= 0)
		ui_sdk_bus_in(&m);
	atomic_store(&asked, ui_front() && ui_front()->ov == UI_OV_DIALOG);
	atomic_fetch_add(&ticks, 1);
	return __real_ui_core_tick();
}

__attribute__((constructor)) static void start(void) {
	snprintf(prefix, sizeof(prefix), "/fw89jo%d.", (int)getpid());
	sem_init(&stop, 0, 0);
	if (bus_set_prefix(prefix) < 0)
		abort();
	atexit(unlink_queues);
	sdk_port_init(bus_open(BUS_EP_UI, 0));
	if (!sdk_port_bus() || bus_subscribe(sdk_port_bus(), BUS_TOPIC_JAVA) < 0 || javad_start() != 0)
		abort();
}
