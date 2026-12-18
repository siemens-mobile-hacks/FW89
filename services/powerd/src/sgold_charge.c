/* SPDX-License-Identifier: MIT */
/*
 * SGOLD charging supervision (doc/powerd.md, "Charging supervision"; doc/hw/sgold-s66-charging.md):
 * the S66 stock's battery process on charge.c's machine in the S66 form, with powerd.c's sampler on
 * the charging tick (D107). sgold_powerd.c's thread calls it; the sampler is its own thread.
 */
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <time.h>
#include <unistd.h>

#include <platform/power.h>
#include <powerd/powerd.h>

#include "core.h"
#include "sgold_charge.h"

#define SAMPLER_STACK  4096
#define CHARGE_LOG_MAX 65536L
#define LOG_DIR        "/data/logs"

static struct {
	bool supported; /* the board charges (power_charge_supported) */
	enum power_charger charger;
	struct charge chg;
	uint32_t next_charge;
	int charge_ret;
	unsigned charge_code;
	uint8_t hist_state, hist_reason;
	bool log_failed;
} S = {.hist_state = 0xFF};

/* The battery sampler, as powerd.c's (D107). */
static struct {
	pthread_mutex_t lock;
	pthread_cond_t cv;
	bool want;
	uint32_t period_ms;
	struct amc amc;
	bool have;
	unsigned q;
} A = {.lock = PTHREAD_MUTEX_INITIALIZER,
        .cv = PTHREAD_COND_INITIALIZER,
        .q = CHARGE_Q_MAX,
        .period_ms = AMC_FAST_MS};

static uint32_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

/* /data/logs only on a mounted /data: never a node on the pseudo file system's /data. */
static bool log_dir(void) {
	struct statfs root, data;
	struct stat st;
	if (stat(LOG_DIR, &st) == 0)
		return S_ISDIR(st.st_mode);
	if (statfs("/", &root) < 0 || statfs("/data", &data) < 0 || data.f_type == root.f_type)
		return false;
	return mkdir(LOG_DIR, 0777) == 0 || errno == EEXIST;
}

__attribute__((format(printf, 1, 2))) static void charge_log(const char *fmt, ...) {
	struct stat st;
	if (!log_dir())
		return;
	if (stat(POWERD_CHARGE_LOG, &st) == 0 && st.st_size >= CHARGE_LOG_MAX) {
		unlink(POWERD_CHARGE_LOG_OLD);
		rename(POWERD_CHARGE_LOG, POWERD_CHARGE_LOG_OLD);
	}
	FILE *f = fopen(POWERD_CHARGE_LOG, "a");
	if (!f) {
		if (!S.log_failed)
			printf("powerd: charge log failed %d\n", -errno);
		S.log_failed = true;
		return;
	}
	S.log_failed = false;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	fprintf(f, "up=%lu ", (unsigned long)ts.tv_sec);
	va_list ap;
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fputc('\n', f);
	fclose(f);
}

/* Every decision: the state, why, the battery (the cycle's L), the request and the temperature;
   to the console, and to the log's file on a change of state or reason or every check. */
static void charge_say(int mv) {
	char temp[12] = "-";
	if (S.chg.last_dk >= 0)
		snprintf(temp, sizeof(temp), "%d", S.chg.last_dk);
	char line[160];
	snprintf(line, sizeof(line),
	        "charge state=%s reason=%s mv=%d ma=%u temp=%s path=%s code=%u duty=%d high=%d low=%d "
	        "ticks=%lu q=%u ret=%d",
	        charge_state_name(S.chg.state), charge_reason_name(S.chg.reason), mv,
	        charge_output(&S.chg), temp, charge_path_name(S.chg.path), S.charge_code, S.chg.duty,
	        S.chg.last_high, S.chg.last_low, (unsigned long)S.chg.ticks, S.chg.step.q,
	        S.charge_ret);
	printf("powerd: %s\n", line);
	fflush(stdout);
	charge_log("%s", line);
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
		power_charge_pulse(on, off);
	}
	pthread_mutex_lock(&A.lock);
	A.period_ms = charge_amc_period(&S.chg);
	pthread_mutex_unlock(&A.lock);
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
				amc_sample(&A.amc, smp[k].mv, smp[k].pulse,
				        smp[k].since_off == UINT32_MAX
				                ? CHARGE_REST_NONE
				                : smp[k].since_off * CHARGE_OS_TICK_US / 1000u);
			int end = amc_end(&A.amc, now);
			if (end >= 0) {
				A.q = charge_q(A.q, end > 0);
				if (end > 0)
					A.have = true;
			}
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
	A.want = want;
	if (want)
		A.q = CHARGE_Q_MAX;
	pthread_cond_broadcast(&A.cv);
	pthread_mutex_unlock(&A.lock);
}

int sgold_charge_init(void) {
	charge_init_form(&S.chg, CHARGE_FORM_S66, power_charge_pulse_ms());
	S.supported = power_charge_supported() && power_charge_pulse_ms() != 0;
	S.charger = power_charger();
	S.charge_ret = power_charge_request(0, NULL);
	if (!power_charger_known()) {
		/* No charger detection: nothing to supervise, and power_charger() stays "none". */
		if (S.supported)
			printf("powerd: charger unknown, no charging\n");
		return 0;
	}
	struct power_temperature t;
	int tr = power_temperature_read(&t);
	printf("powerd: charging %s, charger %s, temperature %d (%s, code %d)\n",
	        S.supported ? "on" : "off", power_charger_name(S.charger), tr == 0 ? t.dk : tr,
	        power_temperature_status_name(power_temperature_status()), t.code);
	pthread_attr_t attr;
	pthread_t th;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, SAMPLER_STACK);
	int ret = pthread_create(&th, &attr, sampler, NULL);
	pthread_attr_destroy(&attr);
	if (ret != 0)
		return -ret;
	pthread_detach(th);
	sampler_want(S.charger != POWER_CHARGER_NONE);
	if (charge_present(&S.chg, S.charger, S.supported)) {
		S.next_charge = now_ms() + CHARGE_TICK_MS;
		output_apply();
	}
	return 0;
}

static void changed(int mv) {
	if (S.chg.state == S.hist_state && S.chg.reason == S.hist_reason)
		return;
	S.hist_state = S.chg.state;
	S.hist_reason = S.chg.reason;
	charge_say(mv);
}

static void events_in(uint32_t events) {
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

bool sgold_charge_poll(uint32_t now, int mv) {
	bool publish = false;
	struct power_charger_event ev;
	while (power_charger_wait(&ev, 0))
		events_in(ev.events);
	enum power_charger c = power_charger();
	if (c != S.charger) {
		S.charger = c;
		publish = true;
		sampler_want(c != POWER_CHARGER_NONE);
		charge_log("charger %s", power_charger_name(c));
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
	struct charge_in in = {.dk = -1};
	pthread_mutex_lock(&A.lock);
	in.q = A.q;
	in.cycle = A.amc.last;
	if (!A.have)
		in.cycle.low = in.cycle.high = -1;
	pthread_mutex_unlock(&A.lock);
	struct power_temperature t;
	in.temp_ok = power_temperature_read(&t) == 0;
	if (in.temp_ok)
		in.dk = t.dk;
	uint8_t state = S.chg.state, reason = S.chg.reason;
	charge_tick(&S.chg, &in, now);
	output_apply();
	if (S.chg.step.peak) {
		printf("powerd: charge peak limit=%s high=%d duty %d>%d\n",
		        charge_peak_name(S.chg.step.peak), S.chg.last_high, S.chg.step.duty_before,
		        S.chg.duty);
		charge_log("peak limit=%s high=%d duty %d>%d", charge_peak_name(S.chg.step.peak),
		        S.chg.last_high, S.chg.step.duty_before, S.chg.duty);
	}
	charge_say(in.cycle.low >= 0 ? in.cycle.low : mv);
	S.hist_state = S.chg.state;
	S.hist_reason = S.chg.reason;
	return publish || state != S.chg.state || reason != S.chg.reason;
}

uint32_t sgold_charge_wait_ms(uint32_t now) {
	if (!S.chg.present)
		return UINT32_MAX;
	return (int32_t)(S.next_charge - now) > 0 ? S.next_charge - now : 0;
}

bool sgold_charge_low(int *mv) {
	if (S.charger == POWER_CHARGER_NONE)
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
	in->state = S.chg.state;
	in->path = S.chg.path;
	in->duty = S.chg.duty;
}

void sgold_charge_status(struct powerd_battery *b) {
	b->charger = (uint8_t)S.charger;
	b->charge = S.chg.state;
	b->charge_reason = S.chg.reason;
	/* Owner decision S3: an inhibited supply charges nothing and shows it (policy_sample). */
	b->charging = S.charger != POWER_CHARGER_NONE && S.chg.state != POWERD_CHARGE_FAULT &&
	              S.chg.state != POWERD_CHARGE_INHIBITED;
}
