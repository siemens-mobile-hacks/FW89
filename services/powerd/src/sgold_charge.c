/* SPDX-License-Identifier: MIT */
/*
 * SGOLD charging supervision (doc/powerd.md, "Charging supervision"; doc/hw/sgold-s66-charging.md):
 * the SGOLD stocks' battery process on charge.c's machine in the board's form, with powerd.c's
 * sampler on the charging tick (D107). sgold_powerd.c's thread calls it; the sampler is its own
 * thread.
 */
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <platform/logs.h>
#include <platform/power.h>
#include <powerd/powerd.h>
#include <storaged/storaged.h>

#include "core.h"
#include "fakes.h"
#include "io.h"
#include "sgold_charge.h"
#include "sgold_gauge.h"

#define SAMPLER_STACK  4096
#define CHARGE_LOG_MAX 65536L

static struct {
	const struct fakes *fakes;
	bool busy;      /* a call */
	bool supported; /* the board charges (power_charge_supported) */
	enum power_charger charger;
	struct charger_settle settle;
	struct charge chg;
	struct charge_end end;
	uint32_t next_charge;
	struct charge_report report;
	int charge_ret;
	unsigned charge_code;
	uint8_t hist_state, hist_reason;
} S = {.hist_state = 0xFF};

/* The battery sampler, as powerd.c's (D107). */
static struct {
	pthread_mutex_t lock;
	pthread_cond_t cv;
	bool want;
	uint32_t period_ms;
	struct amc amc;
	struct amc_health health;
	bool have;
} A = {.lock = PTHREAD_MUTEX_INITIALIZER,
        .cv = PTHREAD_COND_INITIALIZER,
        .health = {.q = CHARGE_Q_MAX, .period_ms = AMC_FAST_MS},
        .period_ms = AMC_FAST_MS};

static uint32_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

__attribute__((format(printf, 1, 2))) static void charge_log(const char *fmt, ...) {
	struct timespec ts;
	char line[200];
	clock_gettime(CLOCK_MONOTONIC, &ts);
	int n = snprintf(line, sizeof(line), "up=%lu ", (unsigned long)ts.tv_sec);
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line + n, sizeof(line) - (size_t)n, fmt, ap);
	va_end(ap);
	powerd_charge_log_line(line, CHARGE_LOG_MAX);
}

/* Every decision: the state, why, the battery (the cycle's L), the request and the temperature;
   to the serial console, to the system log as charge_report() says, and to the charging log's
   file on a change or a check worth it (charge_check_due()). */
static void charge_say(int mv, bool check) {
	static uint8_t file_state;
	static uint32_t file_last;
	uint32_t now = now_ms();
	unsigned what = charge_report(&S.report, &S.chg, S.charge_ret, check, now);
	char temp[12] = "-";
	if (S.chg.last_dk >= 0)
		snprintf(temp, sizeof(temp), "%d", S.chg.last_dk);
	char line[176];
	int n = snprintf(line, sizeof(line),
	        "powerd: charge state=%s reason=%s mv=%d ma=%u temp=%s path=%s code=%u duty=%d high=%d low=%d "
	        "ticks=%lu q=%u ret=%d",
	        charge_state_name(S.chg.state), charge_reason_name(S.chg.reason), mv,
	        charge_output(&S.chg), temp, charge_path_name(S.chg.path), S.charge_code, S.chg.duty,
	        S.chg.last_high, S.chg.last_low, (unsigned long)S.chg.ticks, S.chg.step.q,
	        S.charge_ret);
	if (n < 0 || n >= (int)sizeof(line) - 1)
		n = (int)sizeof(line) - 2;
	if (!check || charge_check_due(&S.chg, &file_state, &file_last, now))
		charge_log("%s", line + sizeof("powerd: ") - 1);
	line[n] = '\n';
	line[n + 1] = '\0';
	if (what & CHARGE_REPORT_STATE)
		printf("%s", line);
	fflush(stdout);
	if (!(what & CHARGE_REPORT_STATE))
		platform_log_console(line, (size_t)n + 1);
	if (what & CHARGE_REPORT_PEAK)
		printf("powerd: charge peak limit=%s high=%d duty %d>%d\n",
		        charge_peak_name(S.chg.step.peak), S.chg.last_high, S.chg.step.duty_before,
		        S.chg.duty);
	if (what & CHARGE_REPORT_SUM) {
		printf("powerd: charge %lu s: state=%s checks=%u changes=%u peaks=%u high=%d low=%d "
		       "duty=%d temp=%s ticks=%lu q=%u\n",
		        (unsigned long)((now - S.report.since) / 1000u), charge_state_name(S.chg.state),
		        S.report.checks, S.report.changes, S.report.peaks, S.report.high, S.report.low,
		        S.chg.duty, temp, (unsigned long)S.chg.ticks, S.chg.step.q);
		charge_report_next(&S.report, now);
	}
	fflush(stdout);
}

/* The request to platform/power, then the pulses; a refused or failed current is a fault (D98). */
static void output_apply(void) {
	unsigned int req = charge_output(&S.chg), code = 0, on, off;
	int ret = power_charge_request(req, &code);
	S.charge_ret = ret;
	S.charge_code = req != 0 ? code : 0;
	if (ret < 0 && req != 0) {
		charge_fault(&S.chg, POWERD_CHARGE_REFUSED);
		S.charge_ret = power_charge_request(0, NULL);
		S.charge_code = 0;
	} else if (req != 0) {
		charge_pulse_ticks(&S.chg, &on, &off);
		if (S.chg.keep)
			power_charge_hold();
		else
			power_charge_pulse(on, off);
	}
	pthread_mutex_lock(&A.lock);
	A.period_ms = charge_amc_period(&S.chg);
	pthread_mutex_unlock(&A.lock);
}

/* The end of each pass of the sampler, under A.lock. */
static void sampler_passed(uint32_t now) {
	amc_health(&A.health, A.period_ms, now);
	if (amc_end(&A.amc, now) > 0) {
		amc_health_cycle(&A.health, now);
		A.have = true;
	}
}

static void *sampler(void *arg) {
	(void)arg;
	uint32_t mask[(AMC_LAP + 31) / 32];
	bool said = false;
	amc_mask(mask);
	for (;;) {
		pthread_mutex_lock(&A.lock);
		while (!A.want)
			pthread_cond_wait(&A.cv, &A.lock);
		amc_init(&A.amc, A.period_ms, now_ms());
		amc_health_init(&A.health, A.period_ms, now_ms());
		A.have = false;
		pthread_mutex_unlock(&A.lock);
		int ret = power_tick_start();
		if (ret < 0) {
			if (!said)
				printf("powerd: charge tick failed %d\n", ret);
			said = true;
			usleep(CHARGE_TICK_MS * 1000u);
			continue;
		}
		bool on = false;
		power_tick_sampling(mask, AMC_LAP, false);
		for (;;) {
			power_tick_wait(on ? 50 : 20);
			uint32_t now = now_ms();
			struct power_tick_sample smp[16];
			unsigned lost = 0, n = power_tick_samples(smp, 16, &lost);
			pthread_mutex_lock(&A.lock);
			bool want = A.want;
			amc_rate(&A.amc, A.period_ms);
			for (unsigned k = 0; k < n; k++)
				amc_sample(&A.amc, smp[k].mv, smp[k].pulse, smp[k].burst,
				        smp[k].since_off == UINT32_MAX
				                ? CHARGE_REST_NONE
				                : smp[k].since_off * CHARGE_OS_TICK_US / 1000u);
			sampler_passed(now);
			bool sampling = want && amc_sampling(&A.amc, now);
			pthread_mutex_unlock(&A.lock);
			if (sampling != on) {
				on = sampling;
				power_tick_sampling(mask, AMC_LAP, on);
			}
			if (!want)
				break;
		}
		power_tick_sampling(mask, AMC_LAP, false);
		power_tick_stop();
	}
	return NULL;
}

static void sampler_want(bool want) {
	pthread_mutex_lock(&A.lock);
	if (want && !A.want) { /* the last charger's readings don't count, whatever the thread does */
		amc_health_init(&A.health, A.period_ms, now_ms());
		A.have = false;
	}
	A.want = want;
	pthread_cond_broadcast(&A.cv);
	pthread_mutex_unlock(&A.lock);
}

static void usb_supply(enum power_charger c) {
#ifndef FW89_RAMBOOT
	storaged_usb(c == POWER_CHARGER_USB);
#else
	(void)c;
#endif
}

int sgold_charge_init(const struct fakes *fakes) {
	S.fakes = fakes;
	charge_init_form(&S.chg, power_charge_s65() ? CHARGE_FORM_S65 : CHARGE_FORM_S66,
	        power_charge_pulse_ms());
	S.supported = power_charge_supported() && power_charge_pulse_ms() != 0;
	/* The PMIC can queue removal then insertion while SieFFS mounts. Start from
	 * the current level, without replaying pre-start removals in charge-only mode. */
	struct power_charger_event ev;
	uint32_t events = 0;
	while (power_charger_wait(&ev, 0))
		events |= ev.events;
	S.charger = fakes_charger(fakes);
	charger_settle_init(&S.settle, S.charger);
	S.charge_ret = power_charge_request(0, NULL);
	if (!power_charger_known() && !fakes->charger) {
		if (!S.supported) /* no charger detection: nothing to supervise */
			return 0;
		printf("powerd: charger unknown\n"); /* until the charger thread has read it */
	}
	struct power_temperature t;
	int tr = power_temperature_read(&t);
	printf("powerd: charging %s, charger %s, temperature %d (%s, code %d)\n",
	        S.supported ? "on" : "off", power_charger_name(S.charger), tr == 0 ? t.dk : tr,
	        power_temperature_status_name(power_temperature_status()), t.code);
	int ret = powerd_thread("battery", POWERD_PRIORITY, SAMPLER_STACK, sampler);
	if (ret != 0)
		return -ret;
	usb_supply(S.charger);
	sampler_want(S.charger != POWER_CHARGER_NONE);
	if (charge_present(&S.chg, S.charger, S.supported)) {
		S.next_charge = now_ms() + CHARGE_TICK_MS;
		output_apply();
	}
	if (!fakes->charger)
		sgold_charge_events(events);
	return 0;
}

static void changed(int mv) {
	if (S.chg.state == S.hist_state && S.chg.reason == S.hist_reason)
		return;
	S.hist_state = S.chg.state;
	S.hist_reason = S.chg.reason;
	charge_say(mv, false);
}

void sgold_charge_events(uint32_t events) {
	uint32_t bad = events & (POWER_CHARGER_EVT_OVERVOLTAGE | POWER_CHARGER_EVT_SHORT |
	                                POWER_CHARGER_EVT_UNEXPECTED);
	if (!bad || !S.chg.present)
		return;
	printf("powerd: charge pmic events 0x%lx, charging goes on\n", (unsigned long)bad);
	charge_log("pmic events=0x%lx%s%s%s high=%d low=%d", (unsigned long)bad,
	        bad & POWER_CHARGER_EVT_OVERVOLTAGE ? " battery-overvoltage" : "",
	        bad & POWER_CHARGER_EVT_SHORT ? " short" : "",
	        bad & POWER_CHARGER_EVT_UNEXPECTED ? " unexpected" : "", S.chg.last_high,
	        S.chg.last_low);
}

enum power_charger sgold_charge_charger(void) {
	return S.charger;
}

void sgold_charge_call(bool busy) {
	S.busy = busy;
}

bool sgold_charge_poll(uint32_t now, int mv) {
	bool publish = false;
	struct power_charger_event ev;
	bool removed = false;
	while (power_charger_wait(&ev, 0)) {
		removed |= (ev.events & POWER_CHARGER_EVT_REMOVED) != 0;
		if (!S.fakes->charger)
			sgold_charge_events(ev.events);
	}
	enum power_charger c = (enum power_charger)charger_settle_events(
	        &S.settle, removed && !S.fakes->charger, fakes_charger(S.fakes), now);
	if (c != S.charger) {
		S.charger = c;
		publish = true;
		usb_supply(c);
		sampler_want(c != POWER_CHARGER_NONE);
		charge_log("charger %s", power_charger_name(c));
		S.end = (struct charge_end){0};
		if (charge_present(&S.chg, c, S.supported)) {
			S.next_charge = now + CHARGE_TICK_MS;
			output_apply();
		}
		S.hist_state = 0xFF;
		changed(mv);
	}
	if (!S.chg.present || (int32_t)(now - S.next_charge) < 0)
		return publish;
	S.next_charge = now + CHARGE_TICK_MS;
	struct charge_in in = {.dk = -1, .busy = S.busy};
	pthread_mutex_lock(&A.lock);
	in.q = amc_health(&A.health, A.period_ms, now);
	in.cycles = A.health.cycles;
	in.cycle = A.amc.last;
	in.cycle.high = amc_take_high(&A.amc);
	if (!A.have)
		in.cycle.low = in.cycle.high = -1;
	pthread_mutex_unlock(&A.lock);
	int dk;
	in.temp_ok = fakes_temperature(S.fakes, &dk);
	if (in.temp_ok)
		in.dk = dk;
	uint8_t state = charge_end_state(&S.end, &S.chg), reason = S.chg.reason;
	charge_tick(&S.chg, &in, now);
	if (charge_end_tick(&S.end, &S.chg, &in.cycle)) {
		printf("powerd: charge ended %s rest=%d\n", S.end.full ? "full" : "early", S.end.rest_mv);
		charge_log("ended %s rest=%d", S.end.full ? "full" : "early", S.end.rest_mv);
		publish = true;
	}
	output_apply();
	if (S.chg.step.peak) {
		charge_log("peak limit=%s high=%d duty %d>%d", charge_peak_name(S.chg.step.peak),
		        S.chg.last_high, S.chg.step.duty_before, S.chg.duty);
	}
	charge_say(in.cycle.low >= 0 ? in.cycle.low : mv, true);
	S.hist_state = S.chg.state;
	S.hist_reason = S.chg.reason;
	return publish || state != charge_end_state(&S.end, &S.chg) || reason != S.chg.reason;
}

uint32_t sgold_charge_wait_ms(uint32_t now) {
	uint32_t settle = charger_settle_wait_ms(&S.settle, now);
	if (!S.chg.present)
		return settle;
	uint32_t check = (int32_t)(S.next_charge - now) > 0 ? S.next_charge - now : 0;
	return check < settle ? check : settle;
}

bool sgold_charge_low(int *mv) {
	if (!policy_reads_cycle(S.charger, S.chg.state, S.chg.reason))
		return false;
	pthread_mutex_lock(&A.lock);
	bool have = A.have;
	int low = A.amc.last.low;
	pthread_mutex_unlock(&A.lock);
	if (have && low > 0)
		*mv = low;
	return have && low > 0;
}

void sgold_charge_display(struct display_in *in) {
	in->state = charge_end_state(&S.end, &S.chg);
	in->path = S.chg.path;
	in->duty = S.chg.duty;
	in->ended = charge_end_rounds(&S.end);
	in->rest_pct = S.end.rest_mv ? sgold_percent(S.end.rest_mv) : -1;
}

void sgold_charge_status(struct powerd_battery *b) {
	b->charger = (uint8_t)S.charger;
	b->charge = charge_end_state(&S.end, &S.chg);
	b->charge_reason = S.chg.reason;
	/* Owner decision S3: a supply that charges nothing shows it (policy_sample). */
	b->charging = S.charger != POWER_CHARGER_NONE && charge_supplies(S.chg.state, S.chg.reason);
}
