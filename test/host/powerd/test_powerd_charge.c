/* SPDX-License-Identifier: MIT */
/*
 * powerd.c's own part of the charging: when its loop runs a check, on the real AMC cycles of a
 * battery with a resistance, with a PMIC that keeps to the programmed current or ignores it (D208).
 */
#include <stdarg.h>

#include "powerd.c"

#include "../lib/check.h"

static uint32_t clock_ms;
static unsigned asked; /* what platform/power was asked for last */

int __wrap_clock_gettime(clockid_t id, struct timespec *ts);
int __wrap_clock_gettime(clockid_t id, struct timespec *ts) {
	(void)id;
	ts->tv_sec = (time_t)(clock_ms / 1000);
	ts->tv_nsec = (long)(clock_ms % 1000) * 1000000;
	return 0;
}

int power_charge_request(unsigned int ma, unsigned int *code) {
	asked = ma;
	*code = power_charge_code(ma);
	return 0;
}

void power_charge_pulse(unsigned int on, unsigned int off) {
	(void)on, (void)off;
}

int power_temperature_read(struct power_temperature *t) {
	memset(t, 0, sizeof(*t));
	t->dk = 2950;
	return 0;
}

static bool radio;
bool telephony_radio_on(void) {
	return radio;
}

bool telephony_dedicated(void) {
	return false;
}

int bus_publish(struct bus *b, enum bus_topic topic, uint16_t type, const void *data, size_t len) {
	(void)b, (void)topic, (void)type, (void)data, (void)len;
	return 0;
}

void powerd_charge_log_line(const char *line, long max) {
	(void)line, (void)max;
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
	return true;
}

const struct power_light_scale *power_light_scale(void) {
	static const struct power_light_scale full = {
	        {100, 100, 100, 100, 100}, {100, 100, 100, 100, 100}};
	return &full;
}

void platform_log_console(const char *text, size_t len) {
	(void)text, (void)len;
}

struct phone {
	int rest, mohm;
	bool ignored; /* the PMIC gives its own 650 mA whatever is asked */
};

static void plug(uint32_t phase) {
	struct power_battery_profile prof;
	clock_ms = 100000;
	power_battery_profile(&prof);
	gauge_init(&P.gauge, &prof);
	shown_init(&P.disp);
	charge_init(&P.chg);
	charge_present(&P.chg, POWER_CHARGER_CHARGER, true);
	P.charger = POWER_CHARGER_CHARGER;
	P.next_charge = clock_ms + CHARGE_TICK_MS;
	A.period_ms = AMC_FAST_MS;
	amc_init(&A.amc, AMC_FAST_MS, clock_ms - phase);
	A.have = false;
	asked = 0;
}

/* Until END: a sample every 5 ms, the loop every LOOP_MS from its phase on. Returns for how long
   the battery was above 4280 mV. */
static uint32_t run(const struct phone *p, uint32_t end, uint32_t phase) {
	static const int programmed[] = {0, 75, 150, 300, 400, 650};
	uint32_t over = 0;
	for (; clock_ms < end; clock_ms += 5) {
		int ma = asked ? p->ignored ? 650 : programmed[power_charge_code(asked)] : 0;
		int mv = p->rest + ma * p->mohm / 1000;
		over += mv > CHARGE_PEAK_MV ? 5 : 0;
		amc_rate(&A.amc, A.period_ms);
		amc_sample(&A.amc, mv, asked != 0, false, asked ? 0 : 20000);
		if (amc_end(&A.amc, clock_ms) > 0)
			A.have = true;
		if (clock_ms % LOOP_MS == phase)
			charge_check(clock_ms);
	}
	return over;
}

/* 0.6 ohm at 4100 mV: an ignored limit gives 4490 mV, for one or two cycles instead of a whole
 * check. */
static void test_early(void) {
	uint32_t most = 0;
	for (uint32_t phase = 0; phase < AMC_FAST_MS; phase += 35) {
		for (int on = 0; on < 2; on++) {
			radio = on;
			struct phone p = {.rest = 4100, .mohm = 600, .ignored = true};
			plug(phase);
			uint32_t over = run(&p, clock_ms + 60000, phase % 100 * 5);
			CHECK(P.chg.probe.unlimited);
			CHECK(over > 0);
			most = over > most ? over : most;
		}
	}
	printf("ignored limit at 4490 mV: at most %lu ms\n", (unsigned long)most);
	CHECK(most <= 2000);
	/* Kept, 0.32 ohm: every step has its 5 s. */
	struct phone good = {.rest = 3950, .mohm = 320};
	plug(0);
	uint32_t from = clock_ms;
	CHECK_INT(run(&good, from + 29000, 0), 0);
	CHECK(!P.chg.probe.limited);
	CHECK_INT(asked, 400);
	run(&good, from + 31000, 0);
	CHECK(P.chg.probe.limited);
}

int main(void) {
	test_early();
	return check_result("test_powerd_charge");
}
