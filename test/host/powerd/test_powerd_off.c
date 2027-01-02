/* SPDX-License-Identifier: MIT */
/*
 * powerd.c itself, with the real gauge, policy, cut-offs and off_limit.c, on a battery that a call
 * drains: when the phone switches off, and how long that takes with telephony answering and stuck.
 * The clock is the test's: the switch-off and its limit take turns in it, whatever the host does.
 */
#include <stdlib.h>
#include <sys/wait.h>
#include <ucontext.h>

#include "powerd.c"
#include "sampler.c"

#include "../lib/check.h"

/* --- The clock ------------------------------------------------------------------------------ */

static uint64_t clock_us = 1000000;
static ucontext_t ctx[2];
static uint64_t wake[2] = {0, UINT64_MAX};
static int cur;
static void *(*limit_fn)(void *);

int __wrap_clock_gettime(clockid_t id, struct timespec *ts);
int __wrap_usleep(useconds_t us);

int __wrap_clock_gettime(clockid_t id, struct timespec *ts) {
	(void)id;
	ts->tv_sec = (time_t)(clock_us / 1000000);
	ts->tv_nsec = (long)(clock_us % 1000000) * 1000;
	return 0;
}

int __wrap_usleep(useconds_t us) {
	int me = cur;

	wake[me] = clock_us + us;
	cur = wake[1] < wake[0] ? 1 : 0;
	if (wake[cur] > clock_us)
		clock_us = wake[cur];
	if (cur != me)
		swapcontext(&ctx[me], &ctx[cur]);
	return 0;
}

static void run_limit(void) {
	limit_fn(NULL);
	wake[1] = UINT64_MAX;
	cur = 0;
	setcontext(&ctx[0]);
}

int powerd_thread(const char *name, int prio, size_t stack, void *(*fn)(void *)) {
	static char mem[256 * 1024];

	(void)stack;
	if (strcmp(name, "off-limit") != 0 || prio <= POWERD_PRIORITY)
		return -EINVAL;
	limit_fn = fn;
	getcontext(&ctx[1]);
	ctx[1].uc_stack.ss_sp = mem;
	ctx[1].uc_stack.ss_size = sizeof(mem);
	makecontext(&ctx[1], run_limit, 0);
	wake[1] = clock_us;
	return 0;
}

/* --- The phone ------------------------------------------------------------------------------ */

enum answer {
	ANSWERS,
	STUCK,
	NEVER
};

static struct {
	int ocv, drop, dk; /* the battery between bursts, the drop in them, 0.1 K */
	int spike;         /* the next low reading in the bursts, once; 0 none */
	int rested_once;   /* the next reading between them, once; 0 none */
	bool call, radio, restart;
	enum answer answer;
	bool recording; /* audiod waits for its file */
	uint64_t work_ends; /* unfinished.h's, and when it had ended */
	uint64_t worked;
	uint64_t told, radio_off, kept, closed, synced, off;
	uint32_t detach;
	char reason[24];
} T;

int power_battery_read(struct power_battery *b) {
	*b = (struct power_battery){.mv = T.rested_once ? T.rested_once : T.ocv, .calibrated = true};
	T.rested_once = 0;
	return 0;
}

unsigned int power_battery_burst_low(int *mv) {
	*mv = T.spike ? T.spike : T.ocv - T.drop;
	T.spike = 0;
	return T.call ? 60 : 0;
}

int power_temperature_read(struct power_temperature *t) {
	memset(t, 0, sizeof(*t));
	t->dk = T.dk;
	return 0;
}

bool telephony_transmit_level(uint8_t *band, uint8_t *pcl) {
	*band = 0;
	*pcl = 5;
	return T.call;
}

bool telephony_radio_on(void) {
	return T.radio;
}

/* Its header's promise is detach_ms + 2 s; NEVER breaks it. */
int telephony_radio_off(uint32_t detach_ms) {
	T.detach = detach_ms;
	if (T.answer == NEVER)
		for (;;)
			usleep(1000000);
	usleep(T.answer == ANSWERS ? 700000 : (detach_ms + 2000) * 1000);
	T.radio = T.call = T.answer == STUCK;
	T.radio_off = clock_us;
	return T.answer == ANSWERS ? 0 : -EIO;
}

void telephony_channels_keep(void) {
	T.kept = clock_us;
}

int bus_publish(struct bus *b, enum bus_topic topic, uint16_t type, const void *data, size_t len) {
	(void)b, (void)topic, (void)len;
	if (type == POWERD_EVT_SHUTDOWN) {
		T.told = clock_us;
		snprintf(T.reason, sizeof(T.reason), "%s", ((const struct powerd_shutdown *)data)->reason);
	}
	return 0;
}

void __wrap_sync(void);
void __wrap_sync(void) {
	T.synced = clock_us;
	usleep(300000);
}

static void (*off_check)(void);

static _Noreturn void end(void) {
	off_check();
	fflush(stdout);
	_exit(failures ? 1 : 0);
}

void power_off(void) {
	T.off = clock_us;
	end();
}

enum power_charger power_charger(void) {
	return POWER_CHARGER_NONE;
}

/* What the switch-off passes on its way. The slowest that still answers: Bluetooth 1 s. */
void bluetooth_shutdown(void) {
	usleep(1000000);
}
int bus_call(struct bus *b, enum bus_endpoint dst, uint16_t type, const void *data, size_t len,
        struct bus_msg *reply, int timeout_ms) {
	(void)b, (void)len, (void)reply;
	if (dst == BUS_EP_AUDIOD && type == AUDIOD_REQ_STOP && T.recording &&
	        ((const struct audiod_msg *)data)->u.value == AUDIOD_STOP_ALL) {
		usleep((timeout_ms < 1600 ? timeout_ms : 1600) * 1000);
		T.closed = timeout_ms < 1600 ? 0 : clock_us;
	}
	return -EAGAIN;
}
void power_restart(void) {
	T.off = clock_us;
	T.restart = true;
	end();
}
/* Asked as long as powerd waits: the thread that still writes ends meanwhile. */
bool storaged_usb_finish(void) {
	if (!T.worked && unfinished_any() && clock_us >= T.work_ends) {
		unfinished_end();
		T.worked = clock_us;
	}
	return true;
}
int powerd_io_flush(unsigned int timeout_ms) {
	(void)timeout_ms;
	return 0;
}
int powerd_music_save(struct bus *b, unsigned int timeout_ms) {
	(void)b, (void)timeout_ms;
	return 0;
}
int platform_log_flush(void) {
	return 0;
}

static bool torch;
bool display_torch_on(void) {
	return torch;
}
int display_torch_set(bool enable) {
	torch = enable;
	return 0;
}

/* The rest of the phone, of no interest here. */
void bluetooth_screen_on(void) {
}
int display_backlight_dim(unsigned int pwm) {
	(void)pwm;
	return 0;
}
int display_backlight_set(unsigned int level) {
	(void)level;
	return 0;
}
bool display_backlight_scale(unsigned int d, unsigned int k) {
	(void)d, (void)k;
	return false;
}
void dsp_get_info(struct dsp_info *info) {
	memset(info, 0, sizeof(*info));
}
int dsp_power_down(void) {
	return 0;
}
void cpu_stats_snapshot(struct cpu_snapshot *out) {
	memset(out, 0, sizeof(*out));
}
bool cpu_load(const struct cpu_snapshot *a, const struct cpu_snapshot *b, struct cpu_load *out) {
	(void)a, (void)b;
	memset(out, 0, sizeof(*out));
	return false;
}
void cpu_sleep_stats(struct cpu_sleep_stats *out) {
	memset(out, 0, sizeof(*out));
}
void cpu_sleep_temperature(int dk) {
	(void)dk;
}
void crystal_tune(int dk) {
	(void)dk;
}
void powerd_charge_log_line(const char *line, long max) {
	(void)line, (void)max;
}
void powerd_state_save(int key, int32_t value) {
	(void)key, (void)value;
}
void powerd_io_tidy(bool on) {
	(void)on;
}
int powerd_leave_mark(const char *path) {
	(void)path;
	return -EROFS;
}
void platform_log_console(const char *text, size_t len) {
	(void)text, (void)len;
}
void vibration_shutdown(void) {
}
void power_charge_end(void) {
}
void watchdog_beat(int id) {
	(void)id;
}
bool watchdog_client(int i, const char **name, uint32_t *timeout_ms, uint32_t *longest_ms) {
	(void)i, (void)name, (void)timeout_ms, (void)longest_ms;
	return false;
}
const struct power_light_scale *power_light_scale(void) {
	static const struct power_light_scale full = {
	        {100, 100, 100, 100, 100}, {100, 100, 100, 100, 100}};
	return &full;
}

/* --- The runs ------------------------------------------------------------------------------- */

#define MIN(n) ((n) * 12)

static void phone(int ocv, int drop, bool call) {
	T.ocv = ocv;
	T.drop = drop;
	T.dk = 2980;
	T.call = T.radio = call;
	P.bus = (struct bus *)&T;
	P.mode = POWERD_MODE_NORMAL;
	P.charger = POWER_CHARGER_NONE;
	struct power_battery_profile prof;
	power_battery_profile(&prof);
	gauge_init(&P.gauge, &prof);
	struct policy_cfg cfg = {.brightness = 10};
	policy_init(&P.pol, &cfg, powerd_now_ms());
	charge_init(&P.chg);
	use_cutoffs((struct power_battery_cutoffs){prof.cutoff_mv, prof.adapt.loaded_mv});
}

/* n ticks of 5 s, the battery falling by mv in each. */
static void ticks(int n, int mv) {
	for (int i = 0; i < n; i++) {
		uint32_t now = powerd_now_ms();
		sample(now);
		apply(policy_tick(&P.pol, now), now);
		T.ocv -= mv;
		usleep(SAMPLE_MS * 1000);
	}
}

static unsigned int ms(uint64_t from, uint64_t to) {
	return (unsigned int)((to - from) / 1000);
}

static void said(const char *what) {
	printf("%s: \"%s\" at %d mV, radio off %u ms, files %u ms, power %u ms after the decision\n",
	        what, T.reason, T.ocv, T.radio_off ? ms(T.told, T.radio_off) : 0,
	        T.synced ? ms(T.told, T.synced) : 0, ms(T.told, T.off));
}

static void still_on(void) {
	CHECK_INT(T.off, 0);
	CHECK_INT(T.told, 0);
}

/* PWR2-1: an empty battery in a call. */
static void empty_answers_end(void) {
	said("empty in a call, the network answers");
	CHECK_STR(T.reason, "battery-empty");
	CHECK_INT(T.detach, POLICY_DETACH_EMPTY_MS);
	CHECK(T.radio_off && T.radio_off <= T.kept && T.kept <= T.synced);
	CHECK(ms(T.told, T.off) <= 2000);
}

static void empty_stuck_end(void) {
	said("empty in a call, layer 1 stuck");
	CHECK_STR(T.reason, "battery-empty");
	CHECK_INT(ms(T.told, T.radio_off), POLICY_DETACH_EMPTY_MS + 2000);
	CHECK(T.synced >= T.radio_off);
	CHECK(ms(T.told, T.off) <= 6000);
}

static void empty_never_end(void) {
	said("empty in a call, telephony never returns");
	CHECK(T.told && !T.radio_off);
	CHECK(ms(T.told, T.off) <= OFF_LIMIT_MS + 500);
}

static void empty(enum answer answer) {
	T.answer = answer;
	phone(3400, 400, true);
	ticks(12, 0);
}
static void empty_answers(void) {
	empty(ANSWERS);
}
static void empty_stuck(void) {
	empty(STUCK);
}
static void empty_never(void) {
	empty(NEVER);
}

/* The user's own switch-off gives the network the stock's time, and is bounded too. */
static void by_hand_end(void) {
	said("switched off by hand in a call, layer 1 stuck");
	CHECK_INT(T.detach, POLICY_DETACH_MS);
	CHECK(ms(T.told, T.off) <= OFF_LIMIT_MS);
}
static void by_hand(void) {
	T.answer = STUCK;
	phone(3900, 200, true);
	ticks(12, 0);
	powerd_shutdown("request");
}

/* The reset leaves no window open (doc/hw/watchdog.md fact 36). */
static void restart_end(void) {
	said("restarted in a call");
	CHECK(T.restart && !T.radio);
	CHECK_INT(T.detach, POLICY_DETACH_MS);
	CHECK(T.radio_off && T.radio_off <= T.synced);
}
static void restarted(void) {
	phone(3900, 200, true);
	ticks(12, 0);
	powerd_restart("request");
}

/* Layer 1 is off for a moment while a DSP that hung restarts: told all the same, or it comes back. */
static void between_end(void) {
	said("switched off by hand while layer 1 starts again");
	CHECK(T.radio_off && T.radio_off <= T.synced);
}
static void between(void) {
	phone(3900, 200, false);
	ticks(12, 0);
	powerd_shutdown("request");
}

/* A recording is closed before the sync, with all the time audiod gives its reader. */
static void recording_end(void) {
	said("switched off by hand while recording");
	CHECK(T.closed && T.closed <= T.synced);
	CHECK(ms(T.told, T.off) <= OFF_LIMIT_MS);
}
static void recording(void) {
	T.answer = STUCK;
	T.recording = true;
	phone(3900, 200, true);
	ticks(12, 0);
	powerd_shutdown("request");
}

/* A copy's clean-up or a package's installation ends before the sync, and nothing new begins. */
static void work_end(void) {
	said("switched off while a package is written");
	CHECK(T.worked && T.worked >= T.work_ends && T.worked <= T.synced);
	CHECK(!unfinished_begin());
}
static void work(const char *reason) {
	phone(3900, 200, true);
	ticks(12, 0);
	CHECK(unfinished_begin());
	T.work_ends = clock_us + 40000000;
	powerd_shutdown(reason);
}
static void work_by_hand(void) {
	work("request");
}
static void work_empty(void) {
	work("battery-empty");
}
/* One that hangs holds the phone on for a limited time. */
static void work_hangs_end(void) {
	said("switched off while a card doesn't answer");
	CHECK(!T.worked && T.synced);
	CHECK(ms(T.told, T.off) <= 180000 + 2 * OFF_LIMIT_MS);
}
static void work_hangs(void) {
	phone(3900, 200, true);
	ticks(12, 0);
	CHECK(unfinished_begin());
	T.work_ends = UINT64_MAX;
	powerd_shutdown("request");
}

/* The UI's countdown ends in a "request" as well: the alert tells the empty battery. */
static void countdown_end(void) {
	said("the UI's countdown on an empty battery");
	CHECK_STR(T.reason, "request");
	CHECK_INT(T.detach, POLICY_DETACH_EMPTY_MS);
}
static void countdown(void) {
	phone(3300, 100, true);
	for (int i = 0; i < MIN(5) && P.bat.alert != POWERD_ALERT_EMPTY; i++)
		ticks(1, 0);
	CHECK_INT(P.bat.alert, POWERD_ALERT_EMPTY);
	powerd_shutdown("request");
}

/* PWR2-3: single wrong readings, in the bursts, between them, and both at once. */
static void single_low(void) {
	phone(3700, 200, true);
	ticks(12, 0);
	T.spike = 2900;
	ticks(12, 0);
	T.rested_once = 3300;
	ticks(12, 0);
	T.spike = 2900;
	T.rested_once = 3300;
	ticks(12, 0);
	CHECK(P.bat.alert != POWERD_ALERT_EMPTY);
}

/* The first readings of a start under load: no 30 s of them yet. */
static void start_low(void) {
	phone(3500, 460, true);
	ticks(POLICY_RESTED - 1, 0);
}

/* PWR2-2: what a call learned goes on after it, with the battery's temperature. */
static void after_call(void) {
	phone(3900, 200, true);
	ticks(MIN(3), 0);
	struct power_battery_cutoffs in_call = P.cutoffs;
	CHECK(in_call.loaded != P.gauge.prof.adapt.loaded_mv);
	T.call = T.radio = false;
	ticks(MIN(3), 0);
	CHECK_INT(P.cutoffs.idle, in_call.idle);
	T.dk = 2630;
	ticks(MIN(1), 0);
	printf("after the call: idle %u mV, at -10 C %u mV\n", in_call.idle, P.cutoffs.idle);
	CHECK(P.cutoffs.idle > in_call.idle + 50);
	CHECK_INT(P.gauge.prof.cutoff_mv, P.cutoffs.idle);
	/* One wrong temperature at the end moves nothing. */
	unsigned int cold = P.cutoffs.idle;
	T.dk = 2980;
	ticks(1, 0);
	CHECK_INT(P.cutoffs.idle, cold);
}

/* A whole discharge, 2 mV a tick: on until the battery is empty, and then off. */
static int cutoff_seen;
static void discharge_end(void) {
	said("discharge");
	CHECK_STR(T.reason, "battery-empty");
	CHECK(T.ocv <= cutoff_seen + 10);
	CHECK(T.ocv >= cutoff_seen - 80);
}
static void discharge(int drop, int call_ticks) {
	phone(3800, drop, true);
	for (int i = 0; i < 400; i++) {
		if (i == call_ticks)
			T.call = T.radio = false;
		cutoff_seen = P.cutoffs.idle > POLICY_COLLAPSE_LOW_MV + drop || !T.call
		                      ? P.cutoffs.idle
		                      : POLICY_COLLAPSE_LOW_MV + drop;
		ticks(1, 2);
	}
	CHECK(!"the phone is still on");
}
static void discharge_call(void) {
	discharge(250, 400);
}
static void discharge_idle(void) {
	discharge(250, 30);
}

static void run(const char *name, void (*body)(void), void (*check)(void)) {
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		alarm(60);
		failures = 0;
		off_check = check;
		body();
		if (check != still_on)
			CHECK(!"the phone never went off");
		end();
	}
	int status = -1;
	waitpid(pid, &status, 0);
	if (status != 0) {
		fprintf(stderr, "%s failed (%#x)\n", name, status);
		failures++;
	}
}

#define RUN(body, check) run(#body, body, check)

static void torch_alerts(void) {
	phone(3900, 100, true);
	torch = true;
	apply(POLICY_ACT_ALERT_LOW, clock_us / 1000);
	CHECK(!torch);
	torch = true;
	apply(POLICY_ACT_ALERT_EMPTY, clock_us / 1000);
	CHECK(!torch);
}

int main(void) {
	RUN(torch_alerts, still_on);
	RUN(empty_answers, empty_answers_end);
	RUN(empty_stuck, empty_stuck_end);
	RUN(empty_never, empty_never_end);
	RUN(by_hand, by_hand_end);
	RUN(restarted, restart_end);
	RUN(between, between_end);
	RUN(recording, recording_end);
	RUN(work_by_hand, work_end);
	RUN(work_empty, work_end);
	RUN(work_hangs, work_hangs_end);
	RUN(countdown, countdown_end);
	RUN(single_low, still_on);
	RUN(start_low, still_on);
	RUN(after_call, still_on);
	RUN(discharge_call, discharge_end);
	RUN(discharge_idle, discharge_end);
	return check_result("test_powerd_off");
}
