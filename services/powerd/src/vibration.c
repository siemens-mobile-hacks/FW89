/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>
#include <syslog.h>
#include <time.h>
#include <platform/vibra.h>
#include <powerd/powerd.h>

#include "io.h"
#include "vibration.h"

#define STOP_RETRY_MS  50u
#define VIBRA_PRIORITY (POWERD_PRIORITY + 1) /* below the watchdog's; asleep between the edges */
#define GUARD_PRIORITY (POWERD_PRIORITY + 2)
#define VIBRA_STACK    4096
#define JAVA_STEP_MS   60     /* a MIDlet's length counts in whole steps of this */
#define HOLD_MAX_MS    60000u /* "until cancelled" ends here if nobody cancels it */
#define STEPS_MAX      16
#define GUARD_MS       250u /* a run this much over its length means that the thread hangs */

/* Times inside a rhythm are in 1/13 ms, so that the stock's ticks of 60/13 ms are whole. */
#define SUB        13u
#define TICK       60u
#define MS_SUB(ms) ((ms) * SUB)

enum { PLAIN, MIDLET, PATTERN };

/* What the motor may do for a plain request and for a MIDlet's: the stock's longest runs at full
 * strength outside its patterns, and a pause as long as the one it keeps. */
#ifdef FW89_SGOLD_FULL
#define PLAIN_ON  240u
#define PLAIN_OFF 130u
#define JAVA_ON   240u
#define JAVA_OFF  60u
#define JAVA_RESTARTS true /* a new request begins with a pulse */
#define JAVA_ZERO_STOPS true
#define SGOLD_TUNES     true
#else
#define PLAIN_ON  500u
#define PLAIN_OFF 500u
#define JAVA_ON   10u
#define JAVA_OFF  10u
#define JAVA_RESTARTS false /* it goes on in the old one's beat */
#define JAVA_ZERO_STOPS false
#define SGOLD_TUNES     false
#endif

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake;
static bool ready, closing;
static uint32_t offered; /* the phone's patterns */
static int own;

/* The stock's own test of the motor (VibraTest, doc/hw/vibra.md): a second on, a second off. */
static const struct vibra_step test_steps[] = {{217, 100}, {217, 0}};
static const struct vibra_pattern test_pattern = {POWERD_PATTERN_TEST, 2, test_steps};

static struct {
	bool on;
	uint8_t kind, number, n, at;
	unsigned owner;
	uint32_t length[STEPS_MAX]; /* 1/13 ms */
	uint8_t code[STEPS_MAX];
	uint64_t edge;       /* when step `at` ends, in 1/13 ms */
	uint64_t start, end; /* ms */
} run;

/* The limit's memory, whatever request is running: the motor's present run and the pause after
 * the last one. */
static struct {
	int driven; /* what the motor has; -1: unknown after a failed write */
	uint8_t kind;
	uint32_t longest; /* ms the present run may last */
	uint64_t since, rest_until;
	uint64_t owed; /* rest_until, if the rhythm doesn't go on after this pause */
	uint64_t retry;
} motor;

/* For the guard, which takes no lock: the thread that holds it may be the one that hangs. */
static atomic_bool running;
static atomic_uint overdue; /* ms, the low 32 bits */
static pthread_mutex_t guard_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t guard_wake;

static uint64_t clock_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static uint64_t later(uint64_t a, uint64_t b) {
	return a > b ? a : b;
}

static uint64_t sooner(uint64_t a, uint64_t b) {
	return a < b ? a : b;
}

/* The pause that keeps the running rhythm's share of on time after a run of `ran` ms. */
static uint32_t rest_after(uint32_t ran) {
	uint32_t on = 0, off = 0;
	for (unsigned i = 0; i < run.n; i++)
		*(run.code[i] ? &on : &off) += run.length[i];
	uint32_t rest = on ? (uint32_t)(((uint64_t)ran * off + on - 1) / on) : 0;
	return rest > VIBRATION_STEP_MS ? rest : VIBRATION_STEP_MS;
}

static bool write_code(int code) {
	if (motor.driven == code)
		return true;
	bool ok = power_vibra_write((unsigned)code);
	motor.driven = ok ? code : -1;
	return ok;
}

/* The clock moves with the system tick. On a tick, `now` is the moment. Between two, or when the
 * write waited for the bus, the motor may have run up to a tick longer than the clock tells. */
static bool motor_off(uint64_t now, bool on_tick) {
	bool ran = motor.since != 0;
	if (!write_code(0))
		return false;
	atomic_store(&running, false);
	if (ran) {
		uint64_t ended = clock_ms();
		if (!on_tick || ended > now)
			now = later(ended, now) + VIBRATION_STEP_MS;
		motor.owed = now + rest_after((uint32_t)(now - motor.since));
		/* Inside a pattern the stock's own pauses count, however short. */
		motor.rest_until = motor.kind == PATTERN ? now + VIBRATION_STEP_MS : motor.owed;
		motor.since = 0;
	}
	return true;
}

/* The rhythm ends here: the next one, whosever it is, waits until the motor has rested. */
static bool cut(uint64_t now, bool on_tick) {
	bool ok = motor_off(now, on_tick);
	motor.rest_until = later(motor.rest_until, motor.owed);
	return ok;
}

/* The only way to a turning motor. False: the write failed. */
static bool motor_on(uint64_t now, uint8_t code) {
	bool first = !motor.since;
	if (first && now < motor.rest_until)
		return true;
	if (first) {
		motor.kind = run.kind;
		motor.since = now;
		atomic_store(&overdue, (unsigned)(now + motor.longest + GUARD_MS));
		atomic_store(&running, true);
		pthread_mutex_lock(&guard_lock);
		pthread_cond_signal(&guard_wake);
		pthread_mutex_unlock(&guard_lock);
	}
	return write_code(code);
}

static uint64_t stop(uint64_t now) {
	run.on = false;
	if (motor.driven >= 0 ? cut(now, true) : now >= motor.retry && cut(now, true))
		return UINT64_MAX;
	if (now >= motor.retry)
		motor.retry = now + STOP_RETRY_MS;
	return motor.retry;
}

/* Goes on to the step of this moment. A pause is entered even when it is already over: it is what
 * the motor's limit rests on, and it may be shorter than a tick. */
static void advance(uint64_t now) {
	while (MS_SUB(now) >= run.edge) {
		run.at = (uint8_t)((run.at + 1) % run.n);
		run.edge += run.length[run.at];
		if (!run.code[run.at])
			break;
	}
}

static uint64_t step(uint64_t now) {
	if (run.on && now < run.start && !motor.driven)
		return run.start;
	if (!run.on || now >= run.end || now < run.start)
		return stop(now);
	/* A pause ends no earlier than the limit allows, and the beat keeps its place. */
	if (run.code[run.at] || now >= motor.rest_until)
		advance(now);
	uint8_t code = run.code[run.at];
	if (motor.since && now - motor.since >= motor.longest)
		code = 0;
	if (!(code ? motor_on(now, code) : motor_off(now, true))) {
		syslog(LOG_WARNING, "vibra: the motor's write failed\n");
		return stop(now);
	}
	uint64_t next = later((run.edge + SUB - 1) / SUB, now + 1);
	if (!motor.since)
		next = code || motor.rest_until > next ? later(motor.rest_until, now + 1) : next;
	else
		next = sooner(next, motor.since + motor.longest);
	return sooner(run.end, next);
}

uint64_t vibration_step(uint64_t now_ms) {
	pthread_mutex_lock(&lock);
	uint64_t next = step(now_ms);
	pthread_mutex_unlock(&lock);
	return next;
}

uint64_t vibration_guard(uint64_t now) {
	if (!atomic_load(&running))
		return UINT64_MAX;
	int32_t left = (int32_t)(atomic_load(&overdue) - (unsigned)now);
	if (left > 0)
		return now + (uint32_t)left;
	/* Again and again while the thread hangs: its next write, late, may switch the motor on. */
	bool ok = power_vibra_write(0);
	atomic_store(&overdue, (unsigned)(now + GUARD_MS));
	syslog(LOG_ERR, "vibra: the motor ran on, switched off%s\n", ok ? "" : ": failed");
	return now + GUARD_MS;
}

static void wait_until(pthread_cond_t *cond, pthread_mutex_t *mutex, uint64_t ms) {
	struct timespec ts = {
	        .tv_sec = (time_t)(ms / 1000u), .tv_nsec = (long)(ms % 1000u) * 1000000};
	if (ms == UINT64_MAX)
		pthread_cond_wait(cond, mutex);
	else
		pthread_cond_timedwait(cond, mutex, &ts);
}

static void *thread(void *arg) {
	(void)arg;
	pthread_mutex_lock(&lock);
	for (;;)
		wait_until(&wake, &lock, step(clock_ms()));
	return NULL;
}

static void *guard_thread(void *arg) {
	(void)arg;
	pthread_mutex_lock(&guard_lock);
	for (;;)
		wait_until(&guard_wake, &guard_lock, vibration_guard(clock_ms()));
	return NULL;
}

int vibration_start(const char *phone) {
	offered = vibration_offered(phone, &own);
	pthread_condattr_t attr;
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_init(&wake, &attr);
	pthread_cond_init(&guard_wake, &attr);
	ready = power_vibra_init();
	int ret = powerd_thread("vibguard", GUARD_PRIORITY, VIBRA_STACK, guard_thread);
	return ret ? ret : powerd_thread("vibra", VIBRA_PRIORITY, VIBRA_STACK, thread);
}

static const struct vibra_pattern *pattern(int number) {
	if (number == POWERD_PATTERN_TEST)
		return &test_pattern;
	for (const struct vibra_pattern *p = vibration_patterns; p->number; p++)
		if (p->number == number && p->n && p->n <= STEPS_MAX)
			return p;
	return NULL;
}

/* The longest time without a pause in a rhythm that repeats, in 1/13 ms. */
static uint32_t longest_run(const uint8_t *code, const uint32_t *length, unsigned n) {
	uint32_t best = 0, now = 0;
	for (unsigned i = 0; i < 2 * n; i++) {
		now = code[i % n] ? now + length[i % n] : 0;
		if (now > best)
			best = now;
	}
	return best;
}

static int begin(unsigned sender, int kind, int number, int strength, int ms, bool locked) {
	uint8_t want[STEPS_MAX], code[STEPS_MAX];
	uint32_t length[STEPS_MAX], once = 0;
	unsigned n = 2;
	const struct vibra_pattern *p = kind == PATTERN ? pattern(number) : NULL;

	if (kind == MIDLET && ms > 0)
		ms -= ms % JAVA_STEP_MS;
	/* As the stock: too short or locked, the request succeeds and does nothing. */
	if (!ms || locked)
		return 0;
	if (p) {
		n = p->n;
		for (unsigned i = 0; i < n; i++) {
			want[i] = p->steps[i].strength;
			length[i] = p->steps[i].ticks * TICK;
			once += length[i];
		}
	} else {
		/* A pattern that the image doesn't have plays as a plain pulse. */
		if (kind == PATTERN)
			kind = PLAIN;
		want[0] = (uint8_t)strength;
		want[1] = 0;
		length[0] = MS_SUB(kind == MIDLET ? JAVA_ON : PLAIN_ON);
		length[1] = MS_SUB(kind == MIDLET ? JAVA_OFF : PLAIN_OFF);
		once = length[0] + length[1];
	}
	int ret = power_vibra_codes(want, code, n);
	if (ret <= 0)
		return ret;

	uint32_t lasts = ms == POWERD_VIBRATE_ONCE ? once / SUB : ms < 0 ? HOLD_MAX_MS : (uint32_t)ms;

	pthread_mutex_lock(&lock);
	uint64_t now = clock_ms(), start = now - now % VIBRATION_STEP_MS + VIBRATION_STEP_MS;
	bool goes_on = run.on && now < run.end && run.kind == kind;
	if (kind == MIDLET)
		goes_on = goes_on && !JAVA_RESTARTS;
	else /* the same pattern asked for longer */
		goes_on = goes_on && number && run.number == number && run.owner == sender &&
		          ms != POWERD_VIBRATE_ONCE;
	/* What rings goes on whatever a game, an app or a ringtone's own notes ask meanwhile. */
	bool rings = run.on && now < run.end && run.kind == PATTERN && kind != PATTERN;
	if (closing || rings) {
		ret = -EBUSY;
	} else if (goes_on) {
		run.owner = sender;
		run.end = start + lasts;
	} else if (!cut(now, false)) {
		run.on = false;
		ret = -EIO;
	} else {
		start = later(start, motor.rest_until);
		run.on = true;
		run.kind = (uint8_t)kind;
		run.number = (uint8_t)number;
		run.owner = sender;
		run.n = (uint8_t)n;
		run.at = 0;
		memcpy(run.code, code, n);
		memcpy(run.length, length, n * sizeof(length[0]));
		run.start = start;
		run.end = start + lasts;
		run.edge = MS_SUB(start) + length[0];
		/* An edge comes up to a tick late. */
		motor.longest = (longest_run(code, length, n) + SUB - 1) / SUB + VIBRATION_STEP_MS;
	}
	pthread_cond_signal(&wake);
	pthread_mutex_unlock(&lock);
	return ret;
}

int vibration_request(unsigned sender, int id, int ms, bool available, bool locked) {
	int kind = id & POWERD_VIBRATE_PATTERN ? PATTERN : id & POWERD_VIBRATE_JAVA ? MIDLET : PLAIN;
	int what = id & 0xff, ret = 0;
	locked = locked && (kind != PLAIN || id & POWERD_VIBRATE_NOTE);

	if (id < 0 || id & ~(0xff | POWERD_VIBRATE_PATTERN | POWERD_VIBRATE_JAVA | POWERD_VIBRATE_NOTE) ||
	        (kind != PATTERN && what > 100) ||
	        ms < (kind == PATTERN ? POWERD_VIBRATE_ONCE : -1))
		return -EINVAL;
	if (kind == MIDLET && what && !ms && !JAVA_ZERO_STOPS) {
		ret = 0; /* the stock takes a MIDlet's vibrate(0) and does nothing */
	} else if (!what || !ms) {
		pthread_mutex_lock(&lock);
		if (run.on && run.owner == sender) {
			run.on = false;
			if (!cut(clock_ms(), false)) {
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
		/* Another phone's, out of a restored backup: this one's motor may not be made for it. */
		if (kind == PATTERN && (what > 31 || !(offered & 1u << what)))
			what = what == POWERD_PATTERN_TEST && !SGOLD_TUNES ? what : own;
		ret = begin(sender, kind, kind == PATTERN ? what : 0, kind == PATTERN ? 100 : what, ms,
		        locked);
	}
#ifdef FW89_DIAGNOSTICS /* the release image logs every level, and a game vibrates often */
	static const char *const names[] = {"", "Java ", "pattern "};
	syslog(LOG_DEBUG, "vibra: %s%d for %d ms: %d\n", names[kind], what, ms, ret);
#endif
	return ret;
}

/* How hard a repeated pattern drives the motor: its longest run (1/13 ms) and its share of on
 * time in 1/1000. */
static void load(const struct vibra_pattern *p, uint32_t *longest, uint32_t *share) {
	uint8_t on[STEPS_MAX];
	uint32_t length[STEPS_MAX], sum = 0, total = 0;
	for (unsigned i = 0; i < p->n; i++) {
		on[i] = p->steps[i].strength >= power_vibra_least();
		length[i] = p->steps[i].ticks * TICK;
		sum += on[i] ? length[i] : 0;
		total += length[i];
	}
	*longest = longest_run(on, length, p->n);
	*share = total ? sum * 1000u / total : 0;
}

uint32_t vibration_offered(const char *phone, int *ring) {
	uint32_t mask = 0, most = UINT32_MAX, share = UINT32_MAX;
	*ring = POWERD_PATTERN_STANDARD;
#ifdef FW89_SGOLD_FULL
	/* The tune the phone's stock rings with. Another phone's is offered only if it drives the
	   motor no longer and no more often. */
	static const struct {
		const char *phone;
		uint8_t number;
	} tunes[] = {{"s66", POWERD_PATTERN_SWELL}, {"me75", POWERD_PATTERN_SWELL},
	        {"sl65", POWERD_PATTERN_QUICK}, {"cf75", POWERD_PATTERN_QUICK}};
	*ring = POWERD_PATTERN_PULSE;
	for (unsigned i = 0; i < sizeof(tunes) / sizeof(tunes[0]); i++)
		if (!strcmp(tunes[i].phone, phone))
			*ring = tunes[i].number;
	const struct vibra_pattern *own = pattern(*ring);
	if (!own)
		return 0;
	load(own, &most, &share);
#else
	(void)phone;
#endif
	for (const struct vibra_pattern *p = vibration_patterns; p->number; p++) {
		uint32_t run_of, share_of;
		load(p, &run_of, &share_of);
		if (pattern(p->number) && run_of <= most && share_of <= share)
			mask |= 1u << p->number;
	}
	return mask;
}

void vibration_shutdown(void) {
	pthread_mutex_lock(&lock);
	closing = true;
	run.on = false;
	if (!motor_off(clock_ms(), false))
		motor_off(clock_ms(), false);
	pthread_mutex_unlock(&lock);
}
