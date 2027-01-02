/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/statfs.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <obexd/obexd.h>
#include <platform/accessory.h>
#include <platform/board.h>
#include <platform/console.h>
#include <platform/cpu.h>
#include <platform/logs.h>
#include <platform/paths.h>
#include <platform/sd.h>
#include <platform/usb.h>
#include <usb/device.h>
#include <settings/settings.h>
#include "storaged/storaged.h"
#include "usb_disk.h"

/* Below the UI, as other background file work (D127). The caller, powerd, runs above it. */
#define USB_PRIORITY 80

#define REPORT_MS    250
#define QUIET_MS     1500 /* without a write: the PC has nothing more to send */
#define EJECTED_MS   1000 /* the PC still asks about a disk it ejected */
#define RECONNECT_MS 500  /* for the PC to notice */

/* Keep both switches in one atomic update. Host eject only changes status.disks. */
enum { DISKS = 1, ADB = 2, BOTH = DISKS | ADB };
enum { KEY_FUNCTIONS = 1 };
static const struct settings_key keys[] = {
        SETTINGS_KEY_INT(KEY_FUNCTIONS, "functions", BOTH, 0, BOTH)};
static const struct settings_ns usb_ns = {.name = "usb", .id = SETTINGS_NS_USB,
        .version = 1, .keys = keys, .n_keys = sizeof(keys) / sizeof(keys[0])};
static struct settings *preferences;
static unsigned preferred = BOTH;
static bool dirty;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool running, present, started;
static unsigned generation;
static struct storaged_usb_status status = {.disks = true};
static char unsaved[STORAGED_USB_NAMES];
static_assert(sizeof(unsaved) == sizeof(usb_work.left_out), "the same names");
static enum storaged_usb_action wanted; /* 0 for none */
static uint32_t reported;
static bool (*debug_usb)(bool active);

static struct {
	unsigned id, count;
	int card; /* its number among the disks, or -1 */
	struct usb_disk disks[4];
	uint64_t bytes; /* on the volumes, for the listing's progress */
	bool attached, adb;
} host;

static uint32_t now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)t.tv_sec * 1000u + (uint32_t)(t.tv_nsec / 1000000);
}

static bool connected(unsigned id) {
	pthread_mutex_lock(&lock);
	bool active = present && generation == id;
	pthread_mutex_unlock(&lock);
	return active;
}

static enum storaged_usb_action wish(void) {
	pthread_mutex_lock(&lock);
	enum storaged_usb_action action = wanted;
	pthread_mutex_unlock(&lock);
	return action;
}

/* The numbers, a few times a second. */
static void report(void) {
	uint32_t now = now_ms();
	if (now - reported < REPORT_MS)
		return;
	reported = now;
	pthread_mutex_lock(&lock);
	struct storaged_usb_status old = status;
	status.files = usb_work.files;
	status.twice = usb_work.conflicts;
	status.read_kib = usb_work.read / 2;
	status.written_kib = usb_work.written / 2;
	status.unsaved_kib = (usb_work.unsaved + 1) / 2;
	if (status.phase == STORAGED_USB_SAVING) {
		status.writes = status.writes || usb_work.total;
		uint8_t percent = usb_work.total ? (uint64_t)usb_work.done * 100 / usb_work.total : 0;
		/* The plan gets more exact on the way. */
		status.percent = percent > status.percent ? percent : status.percent;
	} else if (status.phase == STORAGED_USB_LISTING) {
		uint64_t percent = host.bytes ? usb_work.listed * 100 / host.bytes : 0;
		status.percent = percent < 99 ? percent : 99;
	}
	struct storaged_usb_status new = status;
	pthread_mutex_unlock(&lock);
	if (memcmp(&old, &new, sizeof(new)))
		usb_publish(&new);
}

/* lock held. */
static void set_phase(enum storaged_usb_phase phase) {
	if (status.phase == phase)
		return;
	status.phase = phase;
	status.percent = 0;
	status.writes = false;
	usb_publish(&status);
}

void usb_card_busy(void) {
	pthread_mutex_lock(&lock);
	status.busy++;
	pthread_mutex_unlock(&lock);
}

static void enter(enum storaged_usb_phase phase) {
	pthread_mutex_lock(&lock);
	set_phase(phase);
	pthread_mutex_unlock(&lock);
}

/* Poll both interfaces between files. ADB must be able to finish CNXN
 * before the host times out, even while Linux is probing every disk.
 * Bound the burst so continuous traffic leaves time to build the list. */
static bool serve(void *arg) {
	(void)arg;
	report();
	for (unsigned i = 0; i < 8; ++i) {
		if (!connected(host.id) || wish())
			return false;
		bool ready = usb_configured();
		bool busy = host.adb && debug_usb(ready);
		if (!ready || (!usb_msc_poll(host.disks, host.count) && !busy))
			break;
	}
	return true;
}

static void save_step(void) {
	report();
	/* A PC that reads the card all the time must not hold up the save. */
	for (unsigned i = 0; i < 8 && host.attached && connected(host.id) && usb_configured(); i++)
		if (!usb_msc_poll(host.disks, host.count))
			break;
}

static void save(struct usb_disk *d) {
	if (!d->sync || !d->dirty(d->ctx))
		return;
	pthread_mutex_lock(&lock);
	enum storaged_usb_phase before = status.phase;
	set_phase(STORAGED_USB_SAVING);
	pthread_mutex_unlock(&lock);
	uint32_t start = now_ms();
	d->opening = true;
	usb_work.done = usb_work.total = 0;
	usb_work.step = save_step;
	bool ok = d->sync(d->ctx);
	usb_work.step = NULL;
	reported = now_ms() - REPORT_MS;
	report(); /* whether it wrote anything, even if it was short */
	d->opening = false;
	printf("usb: %s %s in %lu ms\n", d->label, ok ? "saved" : "sync failed", (unsigned long)(now_ms() - start));
	pthread_mutex_lock(&lock);
	if (!ok) {
		status.failures++;
		memcpy(unsaved, usb_work.left_out, sizeof(unsaved));
	}
	/* Without the cable nothing else follows, the next disk's save is shown as the same one. */
	if (host.attached)
		set_phase(before);
	pthread_mutex_unlock(&lock);
}

static void release(struct usb_disk *d) {
	if (d->release)
		d->release(d->ctx);
	d->release = NULL;
	d->sync = NULL;
	/* A synchronize saves too. */
	static unsigned known;
	if (known != usb_work.saves)
		storaged_files_changed();
	known = usb_work.saves;
}

/* Saves what the PC ejected or stopped. True if a disk went back to the phone. The card, the last
 * disk, goes first: it has nothing to save. */
static bool flush(void) {
	bool gone = false;
	for (unsigned i = host.count; i-- > 0;) {
		struct usb_disk *d = &host.disks[i];
		if (!d->flush)
			continue;
		d->flush = false;
		save(d);
		if (d->ejected) {
			release(d);
			gone = true;
		}
	}
	return gone;
}

static bool all_ejected(void) {
	unsigned ejected = 0;
	for (unsigned i = 0; i < host.count; i++) {
		ejected += host.disks[i].ejected;
		if (host.disks[i].sectors && !host.disks[i].ejected)
			return false;
	}
	return ejected;
}

static void open_disks(const char *const *mounts) {
	printf("usb: host configured %u disks\n", host.count);
	usb_work.files = 0;
	usb_work.listed = 0;
	enter(STORAGED_USB_LISTING);
	if (host.card >= 0)
		usb_card_open(&host.disks[host.card]);
	/* The host sees the files as they are now, and the log's writer waits until it is done. */
	platform_log_flush();
	for (unsigned i = 0; i < host.count; ++i)
		host.disks[i].opening = mounts[i] != NULL;
	for (unsigned i = 0; i < host.count && serve(NULL); ++i)
		if (mounts[i])
			usb_files_open(&host.disks[i], mounts[i], serve, NULL);
	for (unsigned i = 0; i < host.count; ++i)
		host.disks[i].opening = false;
	for (unsigned i = 0; i < host.count; ++i)
		printf("usb: %s %lu sectors %s\n", host.disks[i].label,
		        (unsigned long)host.disks[i].sectors, host.disks[i].writable ? "rw" : "ro");
}

#ifdef FW89_DIAGNOSTICS
void storaged_usb_debug(bool (*handler)(bool active)) {
	pthread_mutex_lock(&lock);
	debug_usb = handler;
	status.has_adb = handler != NULL;
	status.adb = status.has_adb && (preferred & ADB);
	pthread_mutex_unlock(&lock);
}
#endif

static void session(unsigned id) {
	struct storaged_usb_status mode;
	storaged_usb_get(&mode);
	if (!mode.disks && !mode.adb) {
		enter(STORAGED_USB_DISCONNECTED);
		return;
	}
	/* A PC lists the disks by their numbers. */
	static const char *const paths[PLATFORM_DRIVES] = {[PLATFORM_DRIVE_DATA] = "/data",
	        [PLATFORM_DRIVE_CACHE] = "/cache", [PLATFORM_DRIVE_CONFIG] = "/config"};
	const char *mounts[4] = {NULL};
	struct platform_board_device dev;
	platform_board_device(&dev);
	memset(&host, 0, sizeof(host));
	host.id = id;
	host.adb = mode.adb;
	host.card = -1;
	unsigned n = 0;
	for (unsigned i = 0; mode.disks && i < PLATFORM_DRIVES; ++i) {
		struct statfs st;
		if (i == PLATFORM_DRIVE_CARD && dev.has_card) {
			host.card = (int)n;
			host.disks[n++].label = "SDCARD";
		} else if (paths[i] && !statfs(paths[i], &st) && st.f_type == 0x53494546) {
			mounts[n] = paths[i];
			host.disks[n++].label = paths[i] + 1;
			host.bytes += (uint64_t)(st.f_blocks - st.f_bfree) * st.f_bsize;
		}
	}
	host.count = n;
	static char serial[PLATFORM_USB_SERIAL_SIZE];
	if ((!n && mode.disks) || !usb_start(n, mode.adb, platform_usb_serial(serial) ? serial : NULL)) {
		printf("usb: start failed (%u disks)\n", n);
		return;
	}
	host.attached = true;
	obexd_serial_detached();
	if (mode.adb)
		printf("usb: ADB attached\n");
	if (!mode.disks)
		enter(STORAGED_USB_ADB);
	printf("usb: pull-up requested, waiting for host\n");
	bool opened = false, ending = false;
	uint32_t written = usb_work.written, last_write = now_ms() - QUIET_MS, gone_at = 0;
	while (connected(id)) {
		if (wish()) {
			if (!opened || now_ms() - last_write >= QUIET_MS)
				break;
			enter(STORAGED_USB_FINISHING);
		}
		bool gone = (mode.disks && all_ejected()) || (opened && usb_deconfigured());
		if (gone) {
			uint32_t now = now_ms();
			if (!ending)
				gone_at = now;
			else if (now - gone_at >= EJECTED_MS)
				break;
		}
		ending = gone;
		bool ready = usb_configured();
		bool busy = mode.adb && debug_usb(ready);
		if (ready && mode.disks) {
			if (!opened) {
				open_disks(mounts);
				opened = true;
				/* The card can already have accepted writes while listing.
				   Retain the normal quiet interval before a mode switch. */
				if (usb_work.written != written) {
					written = usb_work.written;
					last_write = now_ms();
				}
				if (wish() || !connected(id))
					continue;
				report();
				enter(STORAGED_USB_CONNECTED);
			}
			if (host.card >= 0 && usb_card_changed()) {
				host.disks[host.card] = (struct usb_disk){.label = "SDCARD", .sense = 0x062800};
				usb_card_open(&host.disks[host.card]);
			}
			busy |= usb_msc_poll(host.disks, n);
			if (flush())
				platform_log_flush();
			if (usb_work.written != written) {
				written = usb_work.written;
				last_write = now_ms();
			}
			report();
		}
		if (!busy)
			usb_wait();
	}
	host.attached = false;
	if (mode.adb)
		debug_usb(false);
	usb_stop();
	for (unsigned i = n; i-- > 0;) {
		save(&host.disks[i]);
		release(&host.disks[i]);
	}
	reported = now_ms() - REPORT_MS;
	report();
	printf("usb: detached\n");
	platform_log_flush();
}

static bool wait_for_usb(unsigned id) {
	/* The charger can stay present across a cable swap. Serial data may
	 * also sample low, so require a quiet 200 ms window (doc/hw/usb.md), or a second while a PC's
	 * OBEX session is open: a USB cable can take the serial one's place without its end. */
	enum { SAMPLE_MS = 10, SILENT_MS = 200, SESSION_MS = 1000, UNKNOWN_MS = 2000, GONE_POLLS = 3 };
	const struct timespec poll = {.tv_nsec = 100000000L};
	const struct timespec sample = {.tv_nsec = SAMPLE_MS * 1000000L};
	unsigned reads = obexd_serial_reads(), stable = 0, gone = 0, waited = 0;
	enum accessory_usb_path last = ACCESSORY_USB_WAIT;
	bool serial = false; /* asked once for each cable: the question disturbs the line */
	/* On the new connector a USB plug returns our own UART output to RX.
	 * Pause the writers, never the reader. A live PC still resets stable. */
	uint32_t since = now_ms();
	bool paused = false;
	while (connected(id) && !wish()) {
#ifdef FW89_DIAGNOSTICS
		/* A binary session owns the UART until its own heartbeat expires. */
		if (obexd_binary_active()) {
			if (paused)
				platform_console_usb_probe(0);
			paused = false;
			stable = 0;
			nanosleep(&poll, NULL);
			continue;
		}
#endif
		uint32_t lines = accessory_lines();
		enum accessory_usb_path path = accessory_usb_sample(lines);
		unsigned now = obexd_serial_reads();
		uint32_t elapsed = now_ms() - since;

		if (paused && (elapsed >= 750 || obexd_session())) {
			platform_console_usb_probe(0);
			paused = false;
			since = now_ms();
		} else if (!paused && !serial && !obexd_session() && now != reads &&
		           path == ACCESSORY_USB_CANDIDATE && elapsed >= 400 &&
		           accessory_usb_loopback()) {
			platform_console_usb_probe(1);
			paused = true;
			since = now_ms();
			platform_console_drain(200);
		}
		/* A character on the line can read as no cable. */
		gone = serial && now == reads && accessory_detect() == ACCESSORY_NONE ? gone + 1 : 0;
		if (gone == GONE_POLLS)
			serial = false;
		if (path == ACCESSORY_USB_WAIT || serial || path != last || now != reads) {
			reads = now;
			last = path;
			stable = 0;
			if (path == ACCESSORY_USB_WAIT && ++waited == UNKNOWN_MS / 100)
				printf("usb: a PC's power, lines=%02x: no USB cable\n", (unsigned)lines);
		} else if (path == ACCESSORY_USB_UNKNOWN) {
			/* No known cable, but a PC's power. */
			if (++stable > UNKNOWN_MS / SAMPLE_MS)
				printf("usb: unknown cable, lines=%02x\n", (unsigned)lines);
		} else {
			++stable;
		}
		unsigned quiet = path == ACCESSORY_USB_UNKNOWN ? UNKNOWN_MS
		                 : obexd_session()             ? SESSION_MS
		                                               : SILENT_MS;
		if (stable > quiet / SAMPLE_MS) {
			tcdrain(STDOUT_FILENO);
			if (reads != obexd_serial_reads() || !connected(id) || wish()) {
				stable = 0;
				continue;
			}
			bool confirmed = accessory_usb_confirm();
			if (paused) {
				platform_console_usb_probe(0);
				paused = false;
			}
			if (confirmed)
				return true;
			printf("usb: a serial cable with power, not taken\n");
			serial = true;
			stable = 0;
		}
		if (nanosleep(stable ? &sample : &poll, NULL) < 0)
			stable = 0;
	}
	if (paused)
		platform_console_usb_probe(0);
	return false;
}

static void try_usb(unsigned id) {
	if (!wait_for_usb(id))
		return;
#ifdef CPU_SCCU_SLEEP
	cpu_sleep_veto(CPU_SLEEP_VETO_USB, true);
#endif
	sd_usb_clock(true);
	accessory_usb_session(true);
	session(id);
	accessory_usb_session(false);
	sd_usb_clock(false);
#ifdef CPU_SCCU_SLEEP
	cpu_sleep_veto(CPU_SLEEP_VETO_USB, false);
#endif
}

/* Called with lock held, before probing or after releasing the host's disks.
 * Keep filesystem work off the request thread and let further toggles queue. */
static void save_preferences(void) {
	while (dirty) {
		unsigned mode = preferred;
		dirty = false;
		pthread_mutex_unlock(&lock);
		if (!preferences)
			preferences = settings_open(&usb_ns, FW89_VAR_SETTINGS, NULL);
		int ret = preferences ? settings_set_int(preferences, KEY_FUNCTIONS, mode) : -errno;
		if (ret < 0)
			printf("usb: saving settings failed %d\n", ret);
		pthread_mutex_lock(&lock);
	}
}

static void *worker(void *arg) {
	(void)arg;
	unsigned seen = 0;
	pthread_mutex_lock(&lock);
	for (;;) {
		save_preferences();
		if (!present || !started)
			break;
		unsigned id = generation;
		if (id != seen)
			usb_work.read = usb_work.written = 0;
		seen = id;
		pthread_mutex_unlock(&lock);
		try_usb(id);
		pthread_mutex_lock(&lock);
		save_preferences();
		enum storaged_usb_action action = wanted;
		if (started)
			wanted = 0;
		if (!started)
			break;
		if (generation != id) {
			set_phase(STORAGED_USB_OFF);
			continue;
		}
		if (!present)
			break;
		if (!action) {
			/* Host eject. The PC relinquished every disk. */
			if (!status.disks || (status.phase != STORAGED_USB_CONNECTED && status.phase != STORAGED_USB_SAVING))
				break;
			status.disks = false;
		}
		if (!status.disks && !status.adb)
			break;
		set_phase(STORAGED_USB_RECONNECTING);
		pthread_mutex_unlock(&lock);
		nanosleep(&(struct timespec){.tv_nsec = RECONNECT_MS * 1000000L}, NULL);
		pthread_mutex_lock(&lock);
	}
	running = false;
	set_phase(present && status.phase != STORAGED_USB_OFF ? STORAGED_USB_DISCONNECTED : STORAGED_USB_OFF);
	pthread_mutex_unlock(&lock);
	return NULL;
}

/* lock held. */
static void start_worker(void) {
	if ((!present && !dirty) || !started || running)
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
	if (present != attached) {
		generation++;
		present = attached;
		if (attached)
			status.disks = (preferred & DISKS) != 0;
		if (!running)
			set_phase(STORAGED_USB_OFF);
		start_worker();
	}
	pthread_mutex_unlock(&lock);
}

void storaged_usb_start(void) {
	preferences = settings_open(&usb_ns, FW89_VAR_SETTINGS, NULL);
	pthread_mutex_lock(&lock);
	if (preferences)
		preferred = settings_get_int(preferences, KEY_FUNCTIONS);
	status.disks = (preferred & DISKS) != 0;
	status.adb = status.has_adb && (preferred & ADB);
	started = true;
	start_worker();
	pthread_mutex_unlock(&lock);
}

void storaged_usb_get(struct storaged_usb_status *out) {
	pthread_mutex_lock(&lock);
	*out = status;
	pthread_mutex_unlock(&lock);
}

void storaged_usb_unsaved(char names[STORAGED_USB_NAMES]) {
	pthread_mutex_lock(&lock);
	memcpy(names, unsaved, sizeof(unsaved));
	pthread_mutex_unlock(&lock);
}

int storaged_usb_action(enum storaged_usb_action action) {
	int ret = -EAGAIN;
	pthread_mutex_lock(&lock);
	bool change_adb = action == STORAGED_USB_ADB_ON || action == STORAGED_USB_ADB_OFF;
	bool change_disks = action == STORAGED_USB_DISCONNECT || action == STORAGED_USB_DISKS_ON;
	bool on = action == STORAGED_USB_ADB_ON || action == STORAGED_USB_DISKS_ON;
	if (change_adb && !status.has_adb) {
		ret = -ENOTSUP;
	} else if (started && (change_adb || change_disks) &&
	        status.phase != STORAGED_USB_FINISHING && status.phase != STORAGED_USB_SAVING) {
		unsigned bit = change_adb ? ADB : DISKS;
		unsigned mode = on ? preferred | bit : preferred & ~bit;
		bool changed = preferred != mode;
		preferred = mode;
		dirty |= changed;
		bool *enabled = change_adb ? &status.adb : &status.disks;
		if (*enabled != on || changed) {
			*enabled = on;
			if (running)
				wanted = action;
			else
				start_worker();
			usb_publish(&status);
		}
		ret = 0;
	} else if (started && action == STORAGED_USB_SYNC && status.phase == STORAGED_USB_CONNECTED &&
	        !wanted) {
		wanted = action;
		ret = 0;
	}
	pthread_mutex_unlock(&lock);
	return ret;
}

bool storaged_usb_finish(void) {
	pthread_mutex_lock(&lock);
	started = false;
	wanted = STORAGED_USB_DISCONNECT;
	bool done = !running;
	pthread_mutex_unlock(&lock);
	return done;
}
