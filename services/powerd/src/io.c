/* SPDX-License-Identifier: MIT */
/* powerd's threads and its file writer (io.h, D127). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <mediad/msg.h>
#include <platform/flashmap.h>
#include <platform/logs.h>
#include <platform/paths.h>
#include <powerd/powerd.h>
#include <safefile/safefile.h>
#include <settings/settings.h>

#include "io.h"
#include "power_settings.h"

#define WRITER_STACK 12288 /* sieffs writes: 7.7 KB seen on a phone (powerd.c) */
#define LINES        16
#define LOG_LINE_MAX 200
#define KEYS         5 /* enum powerd_setting's ids are 1 .. 4 */
#define STATE(key)   (KEYS + (key) - 1) /* a powerd_state key among the ids */

/* About 40 settings' saves, or a session's log. */
#define TIDY_ROOM 65536u
#ifndef HELD_RETRY_S
#define HELD_RETRY_S 5
#endif

static struct {
	pthread_mutex_t lock;
	pthread_cond_t work, idle;
	char line[LINES][LOG_LINE_MAX];
	long max[LINES];
	unsigned head, count, dropped;
	int32_t value[KEYS + POWERD_STATES];
	unsigned dirty; /* a bit per setting id, then per state key */
	bool busy, started, log_failed, tidy;
	bool held; /* a USB host holds /data: what is queued waits */
	struct settings *set;
	struct bus *bus;
} W = {.lock = PTHREAD_MUTEX_INITIALIZER,
        .work = PTHREAD_COND_INITIALIZER,
        .idle = PTHREAD_COND_INITIALIZER};

int powerd_thread(const char *name, int prio, size_t stack, void *(*fn)(void *)) {
	pthread_attr_t attr;
	pthread_t th;
	struct sched_param sp = {.sched_priority = prio};

	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, stack);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	pthread_attr_setschedparam(&attr, &sp);
	int ret = pthread_create(&th, &attr, fn, NULL);
	pthread_attr_destroy(&attr);
	if (ret == 0)
		pthread_setname_np(th, name);
	return ret;
}

/* -EBUSY while a USB host holds /data: worth another try. Any other failure is said once. */
static int append(const char *line, long max) {
	struct stat st;

	if (!platform_log_enabled())
		return 0;
	int dir = platform_log_dir();
	if (dir < 0)
		return dir;
	if (stat(POWERD_CHARGE_LOG, &st) == 0 && st.st_size >= max) {
		unlink(POWERD_CHARGE_LOG_OLD);
		rename(POWERD_CHARGE_LOG, POWERD_CHARGE_LOG_OLD);
	}
	FILE *f = fopen(POWERD_CHARGE_LOG, "a");
	if (!f) {
		int ret = -errno;
		if (!W.log_failed && ret != -EBUSY)
			printf("powerd: charge log failed %d\n", ret);
		W.log_failed = ret != -EBUSY;
		return ret;
	}
	W.log_failed = false;
	fputs(line, f);
	fputc('\n', f);
	fclose(f);
	return 0;
}

static int save_state(int key, int32_t value) {
	struct settings *s = settings_open(&powerd_battery_ns, FW89_VAR_SETTINGS, NULL);
	int ret = s ? settings_set_int(s, (uint16_t)key, value) : -errno;
	if (s)
		settings_close(s);
	if (ret < 0 && ret != -EBUSY)
		printf("powerd: battery state %d not saved %d\n", key, ret);
	return ret;
}

static int save(int id, int32_t value) {
	if (id >= KEYS)
		return save_state(id - KEYS + 1, value);
	if (!W.set)
		W.set = settings_open(&powerd_settings_ns, FW89_VAR_SETTINGS, W.bus);
	int ret = W.set ? settings_set_int(W.set, (uint16_t)id, value) : -errno;
	if (ret < 0 && ret != -EBUSY)
		printf("powerd: setting %d=%ld not saved %d\n", id, (long)value, ret);
	return ret;
}

static void *writer(void *arg) {
	(void)arg;
	char line[LOG_LINE_MAX + 48];
	unsigned reclaimed = 0;
	pthread_mutex_lock(&W.lock);
	for (;;) {
		while (!W.count && !W.dirty && !W.tidy) {
			W.busy = false;
			pthread_cond_broadcast(&W.idle);
			pthread_cond_wait(&W.work, &W.lock);
		}
		W.busy = true;
		if (W.held) {
			struct timespec until;
			clock_gettime(CLOCK_REALTIME, &until);
			until.tv_sec += HELD_RETRY_S;
			while (W.held && pthread_cond_timedwait(&W.work, &W.lock, &until) == 0)
				;
			W.held = false;
		}
		if (W.dirty) {
			int id = __builtin_ctz(W.dirty);
			int32_t value = W.value[id];
			W.dirty &= ~(1u << id);
			pthread_mutex_unlock(&W.lock);
			int ret = save(id, value);
			pthread_mutex_lock(&W.lock);
			if (ret == -EBUSY) {
				W.dirty |= 1u << id;
				W.held = true;
				pthread_cond_broadcast(&W.idle);
			} else if (ret < 0 && id < KEYS && !(W.dirty & 1u << id)) {
				W.value[id] = W.set ? settings_get_int(W.set, (uint16_t)id) : powerd_setting_key(id)->def;
				pthread_mutex_unlock(&W.lock);
				struct powerd_req req = {.id = id, .value = ret};
				if (W.bus)
					bus_send(W.bus, BUS_EP_POWERD, POWERD_REQ_UNSAVED, &req, sizeof(req));
				pthread_mutex_lock(&W.lock);
			}
			continue;
		}
		if (!W.count) {
			pthread_mutex_unlock(&W.lock);
			int ret = platform_volume_tidy("/data", TIDY_ROOM);
			pthread_mutex_lock(&W.lock);
			reclaimed += ret == 1;
			if (ret <= 0)
				W.tidy = false;
			if (!W.tidy && reclaimed) {
				printf("powerd: /data: %u blocks reclaimed ahead\n", reclaimed);
				reclaimed = 0;
			}
			continue;
		}
		unsigned dropped = W.dropped;
		long max = W.max[W.head];
		snprintf(line, sizeof(line), "%s", W.line[W.head]);
		pthread_mutex_unlock(&W.lock);
		int ret = 0;
		if (dropped) {
			char note[48];
			snprintf(note, sizeof(note), "(%u lines dropped)", dropped);
			ret = append(note, max);
		}
		if (ret != -EBUSY)
			ret = append(line, max);
		pthread_mutex_lock(&W.lock);
		if (ret == -EBUSY) {
			W.held = true;
			pthread_cond_broadcast(&W.idle);
			continue;
		}
		W.dropped -= dropped;
		W.head = (W.head + 1) % LINES;
		W.count--;
	}
	return NULL;
}

void powerd_io_start(struct bus *bus) {
	W.bus = bus;
	for (int id = 1; id < KEYS; id++) {
		const struct settings_key *k = powerd_setting_key(id);
		W.value[id] = k ? k->def : 0;
	}
	if (access(FW89_VAR_SETTINGS "/power", F_OK) == 0) {
		W.set = settings_open(&powerd_settings_ns, FW89_VAR_SETTINGS, bus);
		for (int id = 1; W.set && id < KEYS; id++)
			if (powerd_setting_key(id))
				W.value[id] = settings_get_int(W.set, (uint16_t)id);
	}
	if (access(FW89_VAR_SETTINGS "/battery", F_OK) == 0) {
		struct settings *s = settings_open(&powerd_battery_ns, FW89_VAR_SETTINGS, NULL);
		if (s) {
			for (int key = 1; key <= POWERD_STATES; key++)
				W.value[STATE(key)] = settings_get_int(s, (uint16_t)key);
			settings_close(s);
		}
	}
	int ret = powerd_thread("powerd-io", POWERD_IO_PRIORITY, WRITER_STACK, writer);
	if (ret != 0)
		printf("powerd: writer thread failed %d\n", -ret);
	W.started = ret == 0;
}

int32_t powerd_setting_get(int id) {
	if (id <= 0 || id >= KEYS || !powerd_setting_key(id))
		return 0;
	pthread_mutex_lock(&W.lock);
	int32_t v = W.value[id];
	pthread_mutex_unlock(&W.lock);
	return v;
}

int powerd_setting_set(int id, int32_t value) {
	const struct settings_key *k = id > 0 && id < KEYS ? powerd_setting_key(id) : NULL;
	if (!k)
		return -ENOENT;
	if (value == POWERD_VALUE_DEFAULT)
		value = k->def;
	if (value < k->min || value > k->max)
		return -ERANGE;
	pthread_mutex_lock(&W.lock);
	W.value[id] = value;
	if (W.started) {
		W.dirty |= 1u << id;
		pthread_cond_signal(&W.work);
	}
	pthread_mutex_unlock(&W.lock);
	if (!W.started)
		save(id, value);
	return 0;
}

int32_t powerd_state_get(int key) {
	return W.value[STATE(key)];
}

void powerd_state_save(int key, int32_t value) {
	pthread_mutex_lock(&W.lock);
	bool changed = value != W.value[STATE(key)];
	W.value[STATE(key)] = value;
	if (changed && W.started) {
		W.dirty |= 1u << STATE(key);
		pthread_cond_signal(&W.work);
	}
	pthread_mutex_unlock(&W.lock);
	if (changed && !W.started)
		save_state(key, value);
}

void powerd_charge_log_line(const char *line, long max) {
	if (!W.started) {
		append(line, max);
		return;
	}
	pthread_mutex_lock(&W.lock);
	if (W.count == LINES) {
		W.dropped++;
	} else {
		unsigned i = (W.head + W.count) % LINES;
		snprintf(W.line[i], LOG_LINE_MAX, "%s", line);
		W.max[i] = max;
		W.count++;
		pthread_cond_signal(&W.work);
	}
	pthread_mutex_unlock(&W.lock);
}

void powerd_io_tidy(bool on) {
	pthread_mutex_lock(&W.lock);
	W.tidy = on && W.started;
	if (W.tidy)
		pthread_cond_signal(&W.work);
	pthread_mutex_unlock(&W.lock);
}

int powerd_io_flush(unsigned int timeout_ms) {
	struct timespec until;
	int ret = 0;

	clock_gettime(CLOCK_REALTIME, &until);
	until.tv_sec += timeout_ms / 1000u;
	until.tv_nsec += (long)(timeout_ms % 1000u) * 1000000L;
	if (until.tv_nsec >= 1000000000L) {
		until.tv_sec++;
		until.tv_nsec -= 1000000000L;
	}
	pthread_mutex_lock(&W.lock);
	W.tidy = false;
	if (W.held) { /* one more try */
		W.held = false;
		pthread_cond_signal(&W.work);
	}
	while (W.started && ret == 0 && !W.held && (W.busy || W.count || W.dirty))
		ret = pthread_cond_timedwait(&W.idle, &W.lock, &until);
	pthread_mutex_unlock(&W.lock);
	return ret == 0 && !(W.started && W.held) ? 0 : -ETIMEDOUT;
}

int powerd_music_save(struct bus *bus, unsigned int timeout_ms) {
	struct mediad_msg stop = {.type = MEDIAD_REQ_STOP, .u.item.flag = MEDIAD_STOP_OFF};
	struct bus_msg reply;
	int ret = bus_call(bus, BUS_EP_MEDIAD, MEDIAD_REQ_STOP, &stop, sizeof(stop), &reply,
	        (int)timeout_ms);
	if (ret == -ENOENT) /* not started: nothing to save */
		return 0;
	return ret < 0 ? ret : reply.h.status;
}

int powerd_leave_mark(const char *path) {
	safefile_mkdirs(FW89_VAR);
	int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0600);
	if (fd < 0)
		return -errno;
	close(fd);
	return 0;
}
