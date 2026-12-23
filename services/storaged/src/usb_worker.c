/* SPDX-License-Identifier: MIT */
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/statfs.h>
#include <time.h>
#include <obexd/obexd.h>
#include <platform/accessory.h>
#include <platform/board.h>
#include <platform/cpu.h>
#include <platform/logs.h>
#include <platform/sd.h>
#include <platform/usb.h>
#include "storaged/storaged.h"
#include "usb_disk.h"

/* Below the UI, as other background file work (D127). The caller, powerd, runs above it. */
#define USB_PRIORITY 80

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool running, present, started;
static unsigned generation;

static bool connected(unsigned id) {
	pthread_mutex_lock(&lock);
	bool active = present && generation == id;
	pthread_mutex_unlock(&lock);
	return active;
}

struct opening {
	unsigned id, count;
	struct usb_disk *disks;
};

/* The PC must get answers while the files are listed: Linux gives up on a disk after about 20 s. */
static bool serve(void *arg) {
	struct opening *o = arg;
	while (connected(o->id)) {
		if (!usb_configured() || !usb_msc_poll(o->disks, o->count))
			return true;
	}
	return false;
}

static void session(unsigned id) {
	static const char *const paths[] = {"/data", "/cache", "/config"};
	const char *mounts[4];
	struct usb_disk disks[4] = {0};
	struct platform_board_device dev;
	platform_board_device(&dev);
	unsigned n = dev.has_card;
	if (dev.has_card)
		disks[0].label = "SDCARD";
	for (unsigned i = 0; i < 3; ++i) {
		struct statfs st;
		if (!statfs(paths[i], &st) && st.f_type == 0x53494546) {
			mounts[n] = paths[i];
			disks[n++].label = paths[i] + 1;
		}
	}
	if (!n || !usb_start(n)) {
		printf("usb: start failed (%u disks)\n", n);
		return;
	}
	obexd_serial_detached();
	printf("usb: pull-up requested, waiting for host\n");
	bool opened = false;
	unsigned ejected = 0;
	while (connected(id)) {
		if (usb_configured()) {
			if (!opened) {
				printf("usb: host configured %u disks\n", n);
				if (dev.has_card)
					usb_card_open(disks);
				/* The host sees the files as they are now, and the log's writer waits until it is done. */
				platform_log_flush();
				struct opening opening = {id, n, disks};
				for (unsigned i = dev.has_card; i < n; ++i)
					disks[i].opening = true;
				for (unsigned i = dev.has_card; i < n && connected(id); ++i)
					usb_files_open(&disks[i], mounts[i], serve, &opening);
				for (unsigned i = dev.has_card; i < n; ++i)
					disks[i].opening = false;
				for (unsigned i = 0; i < n; ++i)
					printf("usb: %s %lu sectors %s\n", disks[i].label,
					        (unsigned long)disks[i].sectors, disks[i].writable ? "rw" : "ro");
				opened = true;
			}
			if (dev.has_card && usb_card_changed()) {
				disks[0] = (struct usb_disk){.label = "SDCARD", .sense = 0x062800};
				usb_card_open(disks);
			}
			bool busy = usb_msc_poll(disks, n);
			unsigned gone = 0;
			for (unsigned i = 0; i < n; ++i)
				gone += disks[i].ejected;
			if (gone > ejected)
				platform_log_flush();
			ejected = gone;
			if (busy)
				continue;
		}
		usb_wait();
	}
	usb_stop();
	for (unsigned i = 0; i < n; ++i) {
		struct usb_disk *d = &disks[i];
		if (!d->ejected && d->release) {
			if (d->sync && !d->sync(d->ctx))
				printf("usb: %s sync failed on unplug\n", d->label);
			d->release(d->ctx);
		}
	}
	printf("usb: detached\n");
	platform_log_flush();
}

static bool wait_for_usb(unsigned id) {
	/* The charger can stay present across a cable swap. Serial data may
	 * also sample low, so require a quiet 200 ms window (doc/hw/usb.md). */
	enum { SAMPLE_MS = 10, QUIET_MS = 200 };
	const struct timespec poll = {.tv_nsec = 100000000L};
	const struct timespec sample = {.tv_nsec = SAMPLE_MS * 1000000L};
	unsigned reads = obexd_serial_reads(), stable = 0;
	while (connected(id)) {
		enum accessory_usb_path path = accessory_usb_sample();
		if (path == ACCESSORY_USB_DEDICATED)
			return true;
		unsigned now = obexd_serial_reads();
		if (path == ACCESSORY_USB_WAIT || now != reads) {
			reads = now;
			stable = 0;
		} else if (++stable == 1 + QUIET_MS / SAMPLE_MS) {
			return true;
		}
		if (nanosleep(stable ? &sample : &poll, NULL) < 0)
			stable = 0;
	}
	return false;
}

static void try_usb(unsigned id) {
	if (!wait_for_usb(id))
		return;
#ifdef CPU_SCCU_SLEEP
	cpu_sleep_veto(CPU_SLEEP_VETO_USB, true);
#endif
	sd_usb_clock(true);
	session(id);
	sd_usb_clock(false);
#ifdef CPU_SCCU_SLEEP
	cpu_sleep_veto(CPU_SLEEP_VETO_USB, false);
#endif
}

static void *worker(void *arg) {
	(void)arg;
	pthread_mutex_lock(&lock);
	while (present) {
		unsigned id = generation;
		pthread_mutex_unlock(&lock);
		try_usb(id);
		pthread_mutex_lock(&lock);
		if (generation == id)
			break;
	}
	running = false;
	pthread_mutex_unlock(&lock);
	return NULL;
}

/* lock held. */
static void start_worker(void) {
	if (!present || !started || running)
		return;
	pthread_attr_t attr;
	pthread_t thread;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 24576);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &(struct sched_param){.sched_priority = USB_PRIORITY});
	int ret = pthread_create(&thread, &attr, worker, NULL);
	pthread_attr_destroy(&attr);
	if (!ret) {
		running = true;
		pthread_detach(thread);
	} else {
		printf("usb: thread failed %d\n", ret);
	}
}

void storaged_usb(bool attached) {
	pthread_mutex_lock(&lock);
	if (present != attached)
		generation++;
	present = attached;
	start_worker();
	pthread_mutex_unlock(&lock);
}

void storaged_usb_start(void) {
	pthread_mutex_lock(&lock);
	started = true;
	start_worker();
	pthread_mutex_unlock(&lock);
}
