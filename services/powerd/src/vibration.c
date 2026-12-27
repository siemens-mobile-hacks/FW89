/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <pthread.h>
#include <syslog.h>
#include <time.h>
#include <platform/vibra.h>
#include <powerd/powerd.h>

#include "io.h"
#include "vibration.h"

#define STOP_RETRY_MS  50u
#define VIBRA_PRIORITY (POWERD_PRIORITY + 1) /* below the watchdog's; asleep between the edges */
#define VIBRA_STACK    4096
#define JAVA_STEP_MS   60 /* a MIDlet's length counts in whole steps of this */

struct rhythm {
	uint16_t on, off; /* ms */
	bool restarts;    /* a new request begins with a pulse; else it goes on in the old one's beat */
};

/* The motor never runs longer without a pause: the stock's own effect does the same (doc/hw/vibra.md). */
static const struct rhythm steady = {.on = 500, .off = 500, .restarts = true};
/* The stock's, at the nearest ticks: 9.2 on and 9.2 off (SGOLD2), 244.6 on and 64.6 off (SGOLD). */
#ifdef FW89_SGOLD_FULL
static const struct rhythm java = {.on = 240, .off = 60, .restarts = true};
#else
static const struct rhythm java = {.on = 10, .off = 10};
#endif

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake;
static bool ready, closing;
static struct {
	const struct rhythm *rhythm; /* NULL: nothing asked */
	unsigned owner;
	int code;
	uint64_t beat, start, end; /* ms; end UINT64_MAX: until cancelled */
} run;
static int driven; /* what the motor has; -1: unknown after a failed write */
static uint64_t retry;

static uint64_t clock_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static bool drive(int code) {
	if (driven == code)
		return true;
	bool ok = power_vibra_write((unsigned)code);
	driven = ok ? code : -1;
	return ok;
}

static uint64_t sooner(uint64_t a, uint64_t b) {
	return a < b ? a : b;
}

static uint64_t step(uint64_t now) {
	if (run.rhythm && now < run.start)
		return run.start;
	if (run.rhythm && now < run.end) {
		const struct rhythm *r = run.rhythm;
		uint32_t period = r->on + r->off, at = (uint32_t)((now - run.beat) % period);
		if (drive(at < r->on ? run.code : 0))
			return sooner(run.end, now + (at < r->on ? r->on : period) - at);
		syslog(LOG_WARNING, "vibra: the motor's write failed\n");
	}
	run.rhythm = NULL;
	if (driven >= 0 ? drive(0) : now >= retry && drive(0))
		return UINT64_MAX;
	if (now >= retry)
		retry = now + STOP_RETRY_MS;
	return retry;
}

uint64_t vibration_step(uint64_t now_ms) {
	pthread_mutex_lock(&lock);
	uint64_t next = step(now_ms);
	pthread_mutex_unlock(&lock);
	return next;
}

static void *thread(void *arg) {
	(void)arg;
	pthread_mutex_lock(&lock);
	for (;;) {
		uint64_t next = step(clock_ms());
		struct timespec ts = {
		        .tv_sec = (time_t)(next / 1000u), .tv_nsec = (long)(next % 1000u) * 1000000};
		if (next == UINT64_MAX)
			pthread_cond_wait(&wake, &lock);
		else
			pthread_cond_timedwait(&wake, &lock, &ts);
	}
	return NULL;
}

int vibration_start(void) {
	pthread_condattr_t attr;
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_init(&wake, &attr);
	ready = power_vibra_init();
	return powerd_thread("vibra", VIBRA_PRIORITY, VIBRA_STACK, thread);
}

static int begin(unsigned sender, int id, int ms, bool locked) {
	bool midlet = id & POWERD_VIBRATE_JAVA;
	int strength = id & ~POWERD_VIBRATE_JAVA;

	if (midlet && ms > 0)
		ms -= ms % JAVA_STEP_MS;
	/* As the stock: too short or locked, a MIDlet's request succeeds and does nothing. */
	if (!ms || (midlet && locked))
		return 0;
	int code = power_vibra_code((unsigned)strength);
	if (code <= 0)
		return code;

	pthread_mutex_lock(&lock);
	const struct rhythm *r = midlet ? &java : &steady;
	uint64_t now = clock_ms(), start = now - now % VIBRATION_STEP_MS + VIBRATION_STEP_MS;
	int ret = closing ? -EBUSY : code;
	if (!closing) {
		if (run.rhythm != r || r->restarts || now >= run.end)
			run.beat = start;
		run.rhythm = r;
		run.owner = sender;
		run.code = code;
		run.start = start;
		run.end = ms < 0 ? UINT64_MAX : start + (uint64_t)ms;
	}
	pthread_cond_signal(&wake);
	pthread_mutex_unlock(&lock);
	return ret;
}

int vibration_request(unsigned sender, int id, int ms, bool available, bool locked) {
	int strength = id & ~POWERD_VIBRATE_JAVA, ret = 0;

	if (id < 0 || strength > 100 || ms < -1)
		return -EINVAL;
	if (!strength || !ms) {
		pthread_mutex_lock(&lock);
		if (run.rhythm && run.owner == sender) {
			run.rhythm = NULL;
			if (!drive(0)) {
				ret = -EIO;
				pthread_cond_signal(&wake);
			}
		}
		pthread_mutex_unlock(&lock);
	} else if (closing || !available) {
		ret = -EBUSY;
	} else if (!ready && !(ready = power_vibra_init())) {
		ret = -EIO;
	} else {
		ret = begin(sender, id, ms, locked);
	}
#ifdef FW89_DEBUG /* the release image logs every level, and a game vibrates often */
	syslog(LOG_DEBUG, "vibra: %s%d for %d ms: %d\n", id & POWERD_VIBRATE_JAVA ? "Java " : "",
	        strength, ms, ret);
#endif
	return ret;
}

void vibration_shutdown(void) {
	pthread_mutex_lock(&lock);
	closing = true;
	run.rhythm = NULL;
	if (!drive(0))
		drive(0);
	pthread_mutex_unlock(&lock);
}
