/* SPDX-License-Identifier: MIT */
/* Adapted from 7cmOS os/linux/power_stats.c. Sampling follows UI events. */
#include "history.h"
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <safefile/safefile.h>

static unsigned dominant(const struct battery_log *log, unsigned elapsed) {
	for (unsigned i = 0; i < BATTERY_MIXED; i++)
		if ((uint64_t)log->span[i] * 10 >= (uint64_t)elapsed * 9)
			return i;
	return BATTERY_MIXED;
}

static void sample(struct battery_log *log, uint32_t elapsed) {
	struct battery_history *h = &log->data;
	if (!h->count) {
		if (!h->valid)
			return;
		h->count = 1;
	} else {
		uint64_t ms = (uint64_t)log->point_ms + elapsed;
		unsigned steps = ms / 300000;
		log->point_ms = ms % 300000;
		if (steps > BATTERY_POINTS)
			steps = BATTERY_POINTS;
		while (steps--) {
			h->head = (h->head + 1) % BATTERY_POINTS;
			if (h->count < BATTERY_POINTS)
				h->count++;
			h->level[h->head] = BATTERY_GAP;
		}
	}
	h->level[h->head] = h->valid ? h->percent | (h->external ? BATTERY_EXTERNAL : 0) : BATTERY_GAP;
}

void battery_step(struct battery_log *log, uint32_t now, enum battery_activity activity,
        unsigned percent, unsigned mv, bool external) {
	struct battery_history *h = &log->data;
	uint32_t elapsed = now - log->last_ms;
	log->last_ms = now;
	bool valid = percent <= 100 && mv != 0;
	bool continuous = valid && h->valid && !external && !h->external && percent <= h->percent;
	if (!continuous) {
		log->initial = valid ? percent : 0;
		log->discharge_ms = 0;
		log->modes = 0;
		h->remaining_seconds = 0;
		memset(log->span, 0, sizeof(log->span));
	} else {
		log->discharge_ms += elapsed;
		log->span[log->activity] += elapsed;
		unsigned span = 0;
		for (unsigned i = 0; i < BATTERY_MIXED; i++)
			span += log->span[i];
		unsigned drop = h->percent - percent;
		if (span >= 30000 || drop) {
			if (span)
				log->modes |= 1u << dominant(log, span);
			memset(log->span, 0, sizeof(log->span));
			if (drop) {
				unsigned category = BATTERY_MIXED;
				for (unsigned i = 0; i < BATTERY_MIXED; i++)
					if (log->modes == (1u << i))
						category = i;
				h->drain[category] += drop;
				log->modes = 0;
			}
		}
		unsigned total = log->initial - percent;
		h->remaining_seconds = total && log->discharge_ms >= 120000
		                               ? (log->discharge_ms / 1000) * percent / total
		                               : 0;
	}
	log->activity = activity;
	h->valid = valid;
	h->percent = valid ? percent : 0;
	h->mv = mv;
	h->external = external;
	sample(log, elapsed);
}

/* Fixed-width on-disk layout. Never persist a discharge baseline or a monotonic clock. */
struct saved_history {
	int64_t utc;
	uint64_t idle, active;
	uint32_t drain[BATTERY_ACTIVITIES], point_ms;
	uint16_t head, count;
	uint8_t level[BATTERY_POINTS], version, reserved[6];
	uint32_t sum;
};

_Static_assert(sizeof(struct saved_history) == 352, "battery snapshot layout");

static uint32_t checksum(const struct saved_history *s) {
	const unsigned char *bytes = (const unsigned char *)s;
	uint32_t hash = 2166136261u;
	for (size_t i = 0; i < offsetof(struct saved_history, sum); i++)
		hash = (hash ^ bytes[i]) * 16777619u;
	return hash;
}

int battery_save(const struct battery_log *log, const char *path, int64_t utc) {
	const struct battery_history *h = &log->data;
	struct saved_history s = {.version = 1,
	        .utc = utc,
	        .idle = h->idle_seconds,
	        .active = h->active_seconds,
	        .point_ms = log->point_ms,
	        .head = h->head,
	        .count = h->count};
	memcpy(s.level, h->level, sizeof(s.level));
	memcpy(s.drain, h->drain, sizeof(s.drain));
	s.sum = checksum(&s);
	return safefile_replace(path, &s, sizeof(s));
}

static bool read_snapshot(int fd, struct saved_history *s) {
	char extra;
	bool ok = read(fd, s, sizeof(*s)) == (ssize_t)sizeof(*s) && read(fd, &extra, 1) == 0;
	close(fd);
	if (!ok || s->version != 1 || s->sum != checksum(s) || s->head >= BATTERY_POINTS ||
	        s->count > BATTERY_POINTS || s->point_ms >= 300000)
		return false;
	for (unsigned i = 0; i < BATTERY_POINTS; i++)
		if (s->level[i] != BATTERY_GAP && (s->level[i] & 127) > 100)
			return false;
	return true;
}

static bool complete(const char *path, void *ctx) {
	int fd = open(path, O_RDONLY);
	return fd >= 0 && read_snapshot(fd, ctx);
}

bool battery_restore(struct battery_log *log, const char *path, int64_t utc, uint32_t now) {
	struct saved_history s;
	int fd = safefile_open(path, complete, &s);
	if (fd < 0 || !read_snapshot(fd, &s))
		return false;
	memset(log, 0, sizeof(*log));
	struct battery_history *h = &log->data;
	h->idle_seconds = log->prior_idle = s.idle;
	h->active_seconds = log->prior_active = s.active;
	memcpy(h->drain, s.drain, sizeof(s.drain));
	/* A clock set backwards cannot tell us how long power was off. Keep the
	 * samples in order. Otherwise the first reading advances past missed slots. */
	uint64_t age = utc > s.utc ? (uint64_t)utc - (uint64_t)s.utc : 0;
	log->last_ms = now;
	if (age < 86400) {
		memcpy(h->level, s.level, sizeof(s.level));
		h->head = s.head;
		h->count = s.count;
		log->point_ms = s.point_ms;
		log->last_ms -= (uint32_t)age * 1000u;
	}
	return true;
}
