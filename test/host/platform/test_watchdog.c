/* SPDX-License-Identifier: MIT */
/* Exercise heartbeat races and long registration timeouts with a deterministic clock. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <hal/os.h>
#include <hal/wdt.h>
#include <platform/logs.h>
#include <platform/watchdog.h>

static uint64_t now;
static int beat = -1, stops, renewals, serves;
static char logged[160];

hal_irqstate_t hal_irq_save(void) {
	return 0;
}

void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
}

uint64_t hal_time_us(void) {
	uint64_t sample = now;
	if (beat >= 0) {
		int id = beat;
		beat = -1;
		now++;
		watchdog_beat(id);
	}
	return sample;
}

bool hal_pmic_wdt_lease(uint32_t us) {
	renewals++;
	return us == WATCHDOG_LEASE_MS * 1000u;
}

void hal_pmic_wdt_stop(void) {
	stops++;
}

int hal_os_thread_id(void) {
	return 42;
}

static int reports, report_stops, report_tid;
static char reported[80];

void platform_hang_report(enum platform_hang how, const char *what, int tid, const uint32_t *regs) {
	reports += how == PLATFORM_HANG_CLIENT && !regs;
	report_stops = stops;
	report_tid = tid;
	snprintf(reported, sizeof(reported), "%s", what);
}

bool hal_pmic_wdt_serve(void) {
	serves++;
	return true;
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	va_list ap;
	(void)level;
	va_start(ap, fmt);
	vsnprintf(logged, sizeof(logged), fmt, ap);
	va_end(ap);
}

/* An idle client's event source: input waiting, and the pings it was sent. */
static bool input;
static int pings;

static bool src_pending(void *ctx) {
	(void)ctx;
	return input;
}

static void src_ping(void *ctx) {
	(void)ctx;
	pings++;
}

static const struct watchdog_source src = {src_pending, src_ping, NULL};

/* Checks every WATCHDOG_CHECK_MS for ms; false once one stops serving. */
static bool run_for(uint32_t ms) {
	for (uint32_t t = 0; t < ms; t += WATCHDOG_CHECK_MS) {
		now += WATCHDOG_CHECK_MS * 1000u;
		if (!watchdog_check())
			return false;
	}
	return true;
}

/* A thread that misses an event is caught; one that handles its events, or has none, isn't. */
static int test_event(void) {
	int id = watchdog_register("waiter", 1000u);
	watchdog_source(id, &src);
	watchdog_idle(id);
	if (!run_for(WATCHDOG_PING_MS - 10000u) || stops)
		return 1;
	/* Input seen at a check and handled at once (the thread beats and waits again). */
	for (int i = 0; i < 10; i++) {
		input = true;
		now += WATCHDOG_CHECK_MS * 1000u;
		if (!watchdog_check())
			return 1;
		input = false;
		watchdog_idle(id);
	}
	/* Input that arrives often while the thread handles each in turn. */
	for (int i = 0; i < 20; i++) {
		input = true;
		if (!run_for(WATCHDOG_CHECK_MS))
			return 1;
		watchdog_idle(id);
	}
	input = false;
	watchdog_idle(id);
	if (stops)
		return 1;
	/* Input the thread never takes. */
	input = true;
	if (run_for(WATCHDOG_EVENT_MS + 2 * WATCHDOG_CHECK_MS) || stops != 1)
		return 1;
	/* The report comes first, while the phone is still kept on. */
	if (reports != 1 || report_stops != 0 || report_tid != 42 ||
	    !strstr(reported, "waiter: event not handled"))
		return 1;
	return strstr(logged, "waiter: event not handled") ? 0 : 1;
}

/* An idle thread is pinged after WATCHDOG_PING_MS without a beat, once; one that answers is
   pinged again only after as long; one that ignores it is caught within the lease and a check. */
static int test_ping(void) {
	int id = watchdog_register("sleeper", 1000u);
	watchdog_source(id, &src);
	watchdog_idle(id);
	if (!run_for(WATCHDOG_PING_MS - WATCHDOG_CHECK_MS) || pings != 0)
		return 1;
	if (!run_for(2 * WATCHDOG_CHECK_MS) || pings != 1)
		return 1;
	watchdog_idle(id); /* the answer */
	if (!run_for(WATCHDOG_PING_MS - WATCHDOG_CHECK_MS) || pings != 1 || stops)
		return 1;
	/* A beat of its own (an event) puts the next ping off. */
	watchdog_idle(id);
	if (!run_for(WATCHDOG_PING_MS - WATCHDOG_CHECK_MS) || pings != 1)
		return 1;
	if (!run_for(2 * WATCHDOG_CHECK_MS) || pings != 2)
		return 1;
	if (run_for(WATCHDOG_LEASE_MS + WATCHDOG_CHECK_MS) || stops != 1)
		return 1;
	return strstr(logged, "sleeper: no answer to ping") ? 0 : 1;
}

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	if (strcmp(argv[1], "event") == 0)
		return test_event();
	if (strcmp(argv[1], "ping") == 0)
		return test_ping();
	if (strcmp(argv[1], "idle") == 0) {
		/* An idle client isn't checked; its next beat ends that, and the gap isn't counted. */
		int id = watchdog_register("waiter", 1000u);
		const char *name;
		uint32_t timeout, longest;
		watchdog_idle(id);
		now = 60000000u;
		if (!watchdog_check() || stops != 0)
			return 1;
		if (!watchdog_client(id, &name, &timeout, &longest) || longest != 0)
			return 1;
		watchdog_beat(id);
		now += 1001000u;
		return watchdog_check() || stops != 1 || !strstr(logged, "waiter missed its heartbeat");
	}
	bool race = strcmp(argv[1], "race") == 0;
	uint32_t ms = race ? 1000u : 4294968u;
	int id = watchdog_register("tester", ms);
	if (id < 0)
		return 1;
	now = WATCHDOG_CHECK_MS * 1000u;
	/* A client beats between the timer sample and the locked snapshot. */
	if (race)
		beat = id;
	if (!watchdog_check() || renewals != 1 || stops != 0) {
		fprintf(stderr, "healthy client rejected (%s)\n", argv[1]);
		return 1;
	}
	if (strcmp(argv[1], "shutdown") == 0) {
		watchdog_shutdown();
		watchdog_shutdown();
		return watchdog_check() || !watchdog_shut_down() || stops != 2 || renewals != 1;
	}
	now = (race ? now : 0) + (uint64_t)ms * 1000;
	if (!watchdog_check() || renewals != 2 || serves != 2 || stops != 0)
		return 1;
	now++;
	if (watchdog_check() || watchdog_check() || renewals != 2 || stops != 1)
		return 1;
	watchdog_shutdown();
	return watchdog_shut_down();
}
