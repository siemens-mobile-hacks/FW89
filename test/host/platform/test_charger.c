/* SPDX-License-Identifier: MIT */
/*
 * Charger detection (doc/hw/charging.md): the stock's rules of fact 7 and the start reason of
 * fact 25, then hal/pmic and platform/power's charger code on simulated PMIC registers, for what
 * the emulator can't model (it has no charger and no PMIC interrupt).
 */
#include <errno.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <hal/charge_tick.h>
#include <hal/i2c.h>
#include <hal/keypad.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <platform/power.h>
#include <platform/rtc.h>
#include <peripheral/pmic/D1094XX.h>

#include "../lib/check.h"
#include "fake_charge_tick.h"

/* Simulated PMIC and hardware. */
static uint8_t regs[256];
static unsigned int writes[256];
static unsigned int i2c_ops;
static bool i2c_fail;
static int i2c_error = -EIO;
static unsigned int sleeps, bus_back; /* the bus works again in that sleep */
static uint32_t slept_ms[16];
static void (*sleep_hook)(void);
static bool end_held;
static unsigned int charge_uc_low;
static hal_pmic_irq_handler_t irq_handler;
static void *irq_arg;
static jmp_buf off_jmp;
static unsigned int off_calls;

int hal_i2c_init(void) {
	return 0;
}

int hal_i2c_read_reg(uint8_t addr, uint8_t reg, uint8_t *data, size_t n) {
	(void)addr;
	i2c_ops++;
	if (i2c_fail)
		return i2c_error;
	for (size_t i = 0; i < n; i++)
		data[i] = regs[(uint8_t)(reg + i)];
	return 0;
}

int hal_i2c_write_reg(uint8_t addr, uint8_t reg, uint8_t value) {
	(void)addr;
	i2c_ops++;
	if (i2c_fail)
		return i2c_error;
	regs[reg] = value;
	writes[reg]++;
	return 0;
}

int hal_i2c_write_reg_panic(uint8_t addr, uint8_t reg, uint8_t value) {
	return hal_i2c_write_reg(addr, reg, value);
}

int hal_i2c_write(uint8_t addr, const uint8_t *data, size_t n) {
	(void)addr;
	i2c_ops++;
	if (i2c_fail)
		return i2c_error;
	for (size_t i = 1; i < n; i++) {
		uint8_t reg = (uint8_t)(data[0] + i - 1);
		regs[reg] = data[i];
		writes[reg]++;
	}
	return 0;
}

static void (*log_hook)(const char *fmt);

void hal_mutex_init(hal_mutex_t *m) {
	memset(m, 0, sizeof(*m));
}

static _Thread_local unsigned char self = 1; /* the calling thread, as the mutex's owner */

void hal_mutex_lock(hal_mutex_t *m) {
	unsigned char *owner = (unsigned char *)m->opaque, none = 0;

	CHECK(__atomic_load_n(owner, __ATOMIC_ACQUIRE) != self);
	while (!__atomic_compare_exchange_n(
	        owner, &none, self, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		none = 0;
		usleep(100);
	}
}

bool hal_mutex_timedlock(hal_mutex_t *m, uint32_t timeout_ms) {
	(void)timeout_ms;
	hal_mutex_lock(m);
	return true;
}

void hal_mutex_unlock(hal_mutex_t *m) {
	unsigned char *owner = (unsigned char *)m->opaque;

	CHECK(__atomic_load_n(owner, __ATOMIC_ACQUIRE) == self);
	__atomic_store_n(owner, 0, __ATOMIC_RELEASE);
}

void hal_sem_init(hal_sem_t *s, unsigned int value) {
	memset(s, 0, sizeof(*s));
	s->opaque[0] = (unsigned char)value;
}

void hal_sem_wait(hal_sem_t *s) {
	CHECK(s->opaque[0] > 0); /* single-threaded: a wait must not block */
	if (s->opaque[0] > 0)
		s->opaque[0]--;
}

bool hal_sem_timedwait(hal_sem_t *s, uint32_t timeout_ms) {
	(void)timeout_ms;
	if (s->opaque[0] == 0)
		return false;
	s->opaque[0]--;
	return true;
}

static unsigned int sem_posts;

void hal_sem_post(hal_sem_t *s) {
	sem_posts++;
	s->opaque[0]++;
}

void hal_msleep(uint32_t ms) {
	CHECK(sleeps < 16);
	if (sleeps < 16)
		slept_ms[sleeps++] = ms;
	if (sleep_hook)
		sleep_hook();
	if (sleeps >= bus_back)
		i2c_fail = false;
}

static unsigned int failure_lines;

static void count_failures(const char *fmt) {
	failure_lines += strstr(fmt, "failed") != NULL;
}

/* The bus fails now and works again in the nth sleep from here. */
static void bus_fails(unsigned int n) {
	i2c_fail = true;
	sleeps = failure_lines = 0;
	bus_back = n;
	log_hook = count_failures;
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	va_list ap;

	if (log_hook)
		log_hook(fmt);

	(void)level;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
}

bool hal_keypad_end_held(void) {
	return end_held;
}

static bool alarm_start;

void rtc_alarm_going_off(void) {}

bool rtc_alarm_started(void) {
	return alarm_start;
}

static int charge_uc = -1; /* PM_CHARGE_UC: -1 never driven, else the level */

void hal_pmic_charge_uc_low(void) {
	charge_uc_low++;
	charge_uc = 0;
}

void hal_pmic_charge_uc_high(void) {
	charge_uc = 1;
}

static int irq_error;

int hal_pmic_irq_attach(hal_pmic_irq_handler_t handler, void *arg) {
	/* An event between the first status read and this would raise no edge. */
	CHECK(!power_charger_known());
	irq_handler = handler;
	irq_arg = arg;
	return irq_error;
}

void power_off(void) {
	off_calls++;
	longjmp(off_jmp, 1);
}

/* The PMIC raises its interrupt with these status bytes; the charger thread services it. */
static void interrupt(uint8_t s1, uint8_t s2) {
	regs[D1094XX_IRQ_STATUS_1] = s1;
	regs[D1094XX_IRQ_STATUS_2] = s2;
	CHECK(irq_handler != NULL);
	if (irq_handler == NULL)
		return;
	irq_handler(irq_arg);
	power_charger_service();
}

static uint32_t next_events(void);

static void still_charger(void) {
	CHECK_INT(power_charger(), POWER_CHARGER_CHARGER);
	CHECK_INT(next_events(), 0);
}

static uint32_t next_events(void) {
	struct power_charger_event ev;

	return power_charger_wait(&ev, 0) ? ev.events : 0;
}

/* charging.md fact 7, one rule at a time. */
static void test_eval(void) {
	enum power_charger st = POWER_CHARGER_NONE;

	CHECK_INT(power_charger_eval(&st, 0, 0), 0);
	CHECK_INT(st, POWER_CHARGER_NONE);

	/* (b) charger */
	CHECK_INT(power_charger_eval(&st, 0x01, 0), POWER_CHARGER_EVT_CHARGER);
	CHECK_INT(st, POWER_CHARGER_CHARGER);
	CHECK_INT(power_charger_eval(&st, 0x01, 0), 0);
	/* (a) gone */
	CHECK_INT(power_charger_eval(&st, 0, 0), POWER_CHARGER_EVT_REMOVED);
	CHECK_INT(st, POWER_CHARGER_NONE);
	CHECK_INT(power_charger_eval(&st, 0, 0), 0);

	/* (c) USB, then (b) wins over the USB state when bit 0 comes */
	CHECK_INT(power_charger_eval(&st, 0, 0x10), POWER_CHARGER_EVT_USB);
	CHECK_INT(st, POWER_CHARGER_USB);
	CHECK_INT(power_charger_eval(&st, 0x01, 0), POWER_CHARGER_EVT_CHARGER);
	CHECK_INT(st, POWER_CHARGER_CHARGER);
	/* both: (b) then (c), ends at USB */
	st = POWER_CHARGER_NONE;
	CHECK_INT(
	        power_charger_eval(&st, 0x01, 0x10), POWER_CHARGER_EVT_CHARGER | POWER_CHARGER_EVT_USB);
	CHECK_INT(st, POWER_CHARGER_USB);
	/* both again: state 2 stays, bit 0 moves it to 1 and bit 4 back, as the stock's order does */
	CHECK_INT(
	        power_charger_eval(&st, 0x01, 0x10), POWER_CHARGER_EVT_CHARGER | POWER_CHARGER_EVT_USB);
	CHECK_INT(st, POWER_CHARGER_USB);

	/* (d)-(g) and overtemperature are events only, in any state */
	st = POWER_CHARGER_NONE;
	CHECK_INT(power_charger_eval(&st, 0, 0x08), POWER_CHARGER_EVT_UNKNOWN4);
	CHECK_INT(power_charger_eval(&st, 0, 0x02), POWER_CHARGER_EVT_SHORT);
	CHECK_INT(power_charger_eval(&st, 0, 0x04), POWER_CHARGER_EVT_UNEXPECTED);
	CHECK_INT(power_charger_eval(&st, 0, 0x20), POWER_CHARGER_EVT_OVERVOLTAGE);
	CHECK_INT(power_charger_eval(&st, 0x04, 0), POWER_CHARGER_EVT_OVERTEMP);
	CHECK_INT(st, POWER_CHARGER_NONE);

	/* bits the stock doesn't use for the charger: audio and SIM undervoltage, bit 3, others */
	CHECK_INT(power_charger_eval(&st, 0xEA, 0xC1), 0);
	CHECK_INT(st, POWER_CHARGER_NONE);

	/* a fault doesn't end a charger state while the charger bit stays */
	st = POWER_CHARGER_CHARGER;
	CHECK_INT(power_charger_eval(&st, 0x01, 0x02), POWER_CHARGER_EVT_SHORT);
	CHECK_INT(st, POWER_CHARGER_CHARGER);
	CHECK_INT(
	        power_charger_eval(&st, 0, 0x02), POWER_CHARGER_EVT_REMOVED | POWER_CHARGER_EVT_SHORT);
	CHECK_INT(st, POWER_CHARGER_NONE);
}

/* charging.md fact 25 */
static void test_start(void) {
	CHECK_INT(power_start_decide(true, true, POWER_CHARGER_CHARGER), POWER_START_ALARM);
	CHECK_INT(power_start_decide(false, true, POWER_CHARGER_CHARGER), POWER_START_KEY);
	CHECK_INT(power_start_decide(false, true, POWER_CHARGER_NONE), POWER_START_KEY);
	CHECK_INT(power_start_decide(false, false, POWER_CHARGER_CHARGER), POWER_START_CHARGER);
	CHECK_INT(power_start_decide(false, false, POWER_CHARGER_USB), POWER_START_CHARGER);
	CHECK_INT(power_start_decide(false, false, POWER_CHARGER_NONE), POWER_START_NONE);
	CHECK_STR(power_start_name(POWER_START_KEY), "key");
	CHECK_STR(power_start_name(POWER_START_CHARGER), "charger");
	CHECK_STR(power_start_name(POWER_START_ALARM), "alarm");
	CHECK_STR(power_start_name(POWER_START_NONE), "none");
	CHECK_STR(power_charger_name(POWER_CHARGER_CHARGER), "charger");
	CHECK_STR(power_charger_name(POWER_CHARGER_USB), "usb");
	CHECK_STR(power_charger_name(POWER_CHARGER_NONE), "none");
}

/* hal/pmic refuses what the stock refuses (charging.md fact 2), without touching the bus. */
static void test_guard(void) {
	regs[D1094XX_CHARGE_CONTROL] = 0x5A;
	unsigned int ops = i2c_ops;
	static const uint8_t seq[][2] = {{D1094XX_IRQ_MASK_1, 0}, {D1094XX_CHARGE_CONTROL, 0}};

	CHECK_INT(hal_pmic_write(D1094XX_CHARGE_CONTROL, 0x08), -EPERM);
	CHECK_INT(hal_pmic_write_seq(seq, 2), -EPERM);
	CHECK_INT(hal_pmic_update(D1094XX_CHARGE_CONTROL, 0x04, 0x04), -EPERM);
	CHECK_INT(hal_pmic_update(D1094XX_CHARGE_CONTROL, 0x20, 0), -EPERM);
	CHECK_INT(hal_pmic_update(D1094XX_CHARGE_CONTROL, 0xFF, 0), -EPERM);
	CHECK_INT(i2c_ops, ops);
	CHECK_INT(regs[D1094XX_CHARGE_CONTROL], 0x5A);

	/* bit 3 alone, as a read-modify-write that keeps every other bit */
	CHECK_INT(hal_pmic_charge_bit3_clear(), 0);
	CHECK_INT(regs[D1094XX_CHARGE_CONTROL], 0x52);
	CHECK_INT(i2c_ops, ops + 2);

	CHECK_INT(hal_pmic_switch_off_supplies(), 0);
	CHECK_INT(regs[D1094XX_SUPPLY_ENABLE_1], 0x0D);
	regs[D1094XX_POWER] = 0x10;
	CHECK_INT(hal_pmic_power_off(), 0);
	CHECK_INT(regs[D1094XX_POWER], 0x14);
}

static void reset_pmic(void) {
	memset(regs, 0, sizeof(regs));
	memset(writes, 0, sizeof(writes));
	regs[D1094XX_IRQ_MASK_1] = 0xFF;
	regs[D1094XX_IRQ_MASK_2] = 0xFF;
}

/* The start of FW89 with a charger plugged in and END not held, then plug events. */
static void test_runtime(void) {
	reset_pmic();
	regs[D1094XX_CHARGE_CONTROL] = 0x88; /* bit 3 and bit 7 set, as if left on */
	regs[D1094XX_IRQ_STATUS_1] = 0x01;
	CHECK_INT(power_charger(), POWER_CHARGER_NONE);
	CHECK(!power_charger_known());

	CHECK_INT(power_charger_init(), 0);
	CHECK(power_charger_known());
	CHECK_INT(charge_uc_low, 1);
	CHECK_INT(regs[D1094XX_CHARGE_CONTROL], 0x80); /* only bit 3 cleared */
	CHECK_INT(writes[D1094XX_CHARGE_CONTROL], 1);
	CHECK_INT(regs[D1094XX_IRQ_MASK_1], 0x0A);
	CHECK_INT(regs[D1094XX_IRQ_MASK_2], 0x40);
	CHECK_INT(power_charger(), POWER_CHARGER_CHARGER);
	CHECK_INT(power_start_reason(), POWER_START_CHARGER);
	CHECK(irq_handler != NULL);
	CHECK_INT(next_events(), POWER_CHARGER_EVT_CHARGER);
	CHECK_INT(next_events(), 0);
	CHECK_INT(power_charger_init(), 0); /* second call: nothing */
	CHECK_INT(writes[D1094XX_CHARGE_CONTROL], 1);

	interrupt(0, 0);
	CHECK_INT(power_charger(), POWER_CHARGER_NONE);
	CHECK_INT(next_events(), POWER_CHARGER_EVT_REMOVED);
	interrupt(0, 0x10);
	CHECK_INT(power_charger(), POWER_CHARGER_USB);
	CHECK_INT(next_events(), POWER_CHARGER_EVT_USB);

	/* faults: bit 3 cleared again, the rest of CHARGE_CONTROL kept */
	regs[D1094XX_CHARGE_CONTROL] = 0x9B;
	interrupt(0, 0x12);
	CHECK_INT(regs[D1094XX_CHARGE_CONTROL], 0x93);
	CHECK_INT(next_events(), POWER_CHARGER_EVT_SHORT);
	regs[D1094XX_CHARGE_CONTROL] = 0x08;
	interrupt(0, 0x14);
	CHECK_INT(regs[D1094XX_CHARGE_CONTROL], 0x00);
	CHECK_INT(next_events(), POWER_CHARGER_EVT_UNEXPECTED);
	unsigned int before = writes[D1094XX_CHARGE_CONTROL];
	interrupt(0, 0x30);
	CHECK_INT(next_events(), POWER_CHARGER_EVT_OVERVOLTAGE);
	interrupt(0, 0x18);
	CHECK_INT(next_events(), POWER_CHARGER_EVT_UNKNOWN4);
	CHECK_INT(writes[D1094XX_CHARGE_CONTROL], before);

	/* the queue keeps the newest events when nobody reads it */
	for (int i = 0; i < 20; i++)
		interrupt(i & 1, 0);
	unsigned int n = 0;
	struct power_charger_event ev, last = {0, POWER_CHARGER_NONE};
	while (power_charger_wait(&ev, 0)) {
		last = ev;
		n++;
	}
	CHECK_INT(n, 8);
	CHECK_INT(last.events, POWER_CHARGER_EVT_CHARGER);
	CHECK_INT(last.state, POWER_CHARGER_CHARGER);

	/* a failed status read changes nothing, and is tried again without a further interrupt: the
	   line would raise no other edge. One line in the log, however long it takes. */
	regs[D1094XX_IRQ_STATUS_1] = 0;
	bus_fails(9);
	sleep_hook = still_charger;
	irq_handler(irq_arg);
	power_charger_service();
	log_hook = NULL;
	sleep_hook = NULL;
	CHECK_INT(sleeps, 9);
	CHECK_INT(slept_ms[0], 100);
	CHECK_INT(slept_ms[8], 5000);
	CHECK_INT(failure_lines, 1);
	CHECK_INT(power_charger(), POWER_CHARGER_NONE);
	CHECK_INT(next_events(), POWER_CHARGER_EVT_REMOVED);
	interrupt(1, 0);
	CHECK_INT(next_events(), POWER_CHARGER_EVT_CHARGER);

	/* overtemperature: logged, queued, then the switch-off */
	if (setjmp(off_jmp) == 0)
		interrupt(0x05, 0);
	CHECK_INT(off_calls, 1);
	CHECK_INT(next_events(), POWER_CHARGER_EVT_OVERTEMP);

	/* no write of CHARGE_CONTROL bit 3 = 1, bit 2, bit 5, or a current, at any point */
	CHECK((regs[D1094XX_CHARGE_CONTROL] & 0x2C) == 0);
}

/* powerd's requests (charging.md facts 15-17, 48): the stock's CHARGE_CONTROL writes and
   PM_CHARGE_UC (D98), on every phone, a wall charger only. */
static void test_request(void) {
	reset_pmic();
	regs[D1094XX_CHARGE_CONTROL] = 0x40; /* other bits stay as they are */
	interrupt(0x01, 0);
	(void)next_events();
	unsigned int code = 9;
	/* Every phone charges (the EL71 and E71 image, the S75 and S68 image alike). The EL71 and
	 * E71's stock clears, then sets, two read-modify-writes that keep the other bits; the S75
	 * and S68's writes its shadow's whole value once (charging.md facts 16, 66). */
	CHECK(power_charge_supported());
	enum fw89_phone phone = fw89_board()->phone;
	unsigned int steps = (phone == FW89_PHONE_S75 || phone == FW89_PHONE_S68) ? 1 : 2;
	int ret = power_charge_request(450, &code);
	CHECK_INT(code, 4);
	CHECK_INT(ret, 0);
	CHECK_INT(regs[D1094XX_CHARGE_CONTROL], steps == 1 ? 0x83 : 0xC3);
	CHECK_INT(writes[D1094XX_CHARGE_CONTROL], steps);
	CHECK_INT(charge_uc, 1);
	/* The same code again: no write, the gate high. */
	CHECK_INT(power_charge_request(400, &code), 0);
	CHECK_INT(writes[D1094XX_CHARGE_CONTROL], steps);
	/* 0: the gate low, nothing written, the code remembered (the stock's shadow). */
	CHECK_INT(power_charge_request(0, &code), 0);
	CHECK_INT(code, 0);
	CHECK_INT(charge_uc, 0);
	CHECK_INT(writes[D1094XX_CHARGE_CONTROL], steps);
	CHECK_INT(power_charge_request(450, NULL), 0);
	CHECK_INT(writes[D1094XX_CHARGE_CONTROL], steps);
	CHECK_INT(charge_uc, 1);
	/* Code 5, the pulsed and on/off paths' 0xFFFF: bits 7 and 4 cleared, nothing set. */
	regs[D1094XX_CHARGE_CONTROL] = 0xD3;
	CHECK_INT(power_charge_request(0xFFFF, &code), 0);
	CHECK_INT(code, 5);
	CHECK_INT(regs[D1094XX_CHARGE_CONTROL], steps == 1 ? 0x03 : 0x43);
	CHECK_INT(writes[D1094XX_CHARGE_CONTROL], 2 * steps);
	CHECK_INT(charge_uc, 1);
	/* A failed write: the gate low and the error; the next request writes again. */
	i2c_fail = true;
	CHECK_INT(power_charge_request(75, &code), -EIO);
	i2c_fail = false;
	CHECK_INT(charge_uc, 0);
	CHECK_INT(power_charge_request(75, &code), 0);
	CHECK_INT(regs[D1094XX_CHARGE_CONTROL] & 0x93, 0x80);
	/* USB: refused (no negotiation, D98), the gate low. */
	interrupt(0, 0x10);
	(void)next_events();
	CHECK_INT(power_charge_request(75, &code), -EPERM);
	CHECK_INT(charge_uc, 0);
	/* Unplugged: the shadow forgotten. */
	interrupt(0, 0);
	(void)next_events();
	interrupt(0x01, 0);
	(void)next_events();
	unsigned int before = writes[D1094XX_CHARGE_CONTROL];
	CHECK_INT(power_charge_request(75, &code), 0);
	CHECK_INT(writes[D1094XX_CHARGE_CONTROL], before + steps); /* written again, every step */
	/* No bit 3, 2 or 5 ever. */
	CHECK((regs[D1094XX_CHARGE_CONTROL] & 0x2C) == 0);
	CHECK_INT(hal_pmic_charge_current(0x08, 0, NULL), -EINVAL);
	CHECK_INT(hal_pmic_charge_current(0, 0x20, NULL), -EINVAL);
	CHECK_INT(hal_pmic_charge_write(0x08, NULL), -EINVAL);
	CHECK_INT(hal_pmic_charge_write(0x24, NULL), -EINVAL);
}

static pthread_t remover;
static bool removed;

static void *remove_charger(void *arg) {
	(void)arg;
	self = 2;
	interrupt(0, 0);
	__atomic_store_n(&removed, true, __ATOMIC_RELEASE);
	return NULL;
}

/* In the middle of a request: CHARGE_CONTROL written, PM_CHARGE_UC not yet high. */
static void unplug_in_request(const char *fmt) {
	if (strncmp(fmt, "charger: code", 13))
		return;
	log_hook = NULL;
	CHECK_INT(pthread_create(&remover, NULL, remove_charger, NULL), 0);
	for (int i = 0; i < 100 && !__atomic_load_n(&removed, __ATOMIC_ACQUIRE); i++)
		usleep(1000);
}

/* The charger unplugged while powerd requests a current: the gate ends low, no pulses start, and
   the next charger's request writes the code again. */
static void test_unplug_race(void) {
	unsigned int code;

	reset_pmic();
	interrupt(0, 0);
	interrupt(0x01, 0);
	while (next_events())
		;
	log_hook = unplug_in_request;
	(void)power_charge_request(450, &code);
	CHECK(log_hook == NULL);
	pthread_join(remover, NULL);
	CHECK_INT(charge_uc, 0);
	CHECK_INT(power_charger(), POWER_CHARGER_NONE);
	CHECK_INT(power_tick_start(), 0);
	power_charge_pulse(1, 1);
	fake_charge_tick(1);
	CHECK_INT(charge_uc, 0);
	fake_charge_tick(1);
	CHECK_INT(charge_uc, 0);
	power_tick_stop();
	while (next_events())
		;
	interrupt(0x01, 0);
	(void)next_events();
	unsigned int before = writes[D1094XX_CHARGE_CONTROL];
	CHECK_INT(power_charge_request(450, &code), 0);
	CHECK(writes[D1094XX_CHARGE_CONTROL] > before);
	CHECK_INT(charge_uc, 1);
	CHECK_INT(power_charge_request(0, &code), 0);
}

/* PM_CHARGE_UC after each of n ticks, '1' high. */
static const char *trace(unsigned int n) {
	static char out[32];

	CHECK(n < sizeof(out));
	for (unsigned int i = 0; i < n; i++) {
		fake_charge_tick(1);
		out[i] = charge_uc == 1 ? '1' : '0';
	}
	out[n] = '\0';
	return out;
}

/* The charge tick and the pulsed path (charging.md fact 55, D107), after test_request: a wall
   charger in, a current written. */
static void test_pulse(void) {
	unsigned int code;

	/* No tick yet: the pulses can't start, PM_CHARGE_UC goes low. */
	CHECK(!fake_charge_tick_running());
	CHECK(!power_tick_wait(0));
	power_charge_pulse(2, 3);
	CHECK_INT(charge_uc, 0);
	CHECK_INT(power_tick_start(), 0);
	CHECK(fake_charge_tick_running());

	/* Slots 0 and 2 of a lap of 4 convert, only while sampling is on. */
	static const uint32_t mask[] = {0x5};
	power_tick_sampling(mask, 4, false);
	fake_charge_tick(8);
	CHECK(!power_tick_wait(0));
	power_tick_sampling(mask, 4, true);
	fake_charge_tick(8);
	for (int i = 0; i < 4; i++)
		CHECK(power_tick_wait(0));
	CHECK(!power_tick_wait(0));
	power_tick_sampling(NULL, 0, false);

	/* Two ticks high, three low, from the next tick on, starting high. */
	CHECK_INT(power_charge_request(450, &code), 0);
	CHECK_INT(charge_uc, 1);
	unsigned int before = writes[D1094XX_CHARGE_CONTROL];
	power_charge_pulse(2, 3);
	CHECK_INT(charge_uc, 1);
	CHECK_STR(trace(7), "1000110");
	/* A request while they run leaves PM_CHARGE_UC to them: low in the off phase. */
	CHECK_INT(power_charge_request(450, &code), 0);
	CHECK_INT(charge_uc, 0);
	CHECK_INT(writes[D1094XX_CHARGE_CONTROL], before);
	/* A change of off alone: the off phase under way ends as armed, the next one is shorter. */
	power_charge_pulse(2, 1);
	CHECK_STR(trace(6), "001101");
	/* on 0: stopped at the request's level, high after a current, and held. */
	power_charge_pulse(0, 0);
	CHECK_INT(charge_uc, 1);
	CHECK_STR(trace(4), "1111");
	unsigned int lows = charge_uc_low;
	power_charge_pulse(0, 0); /* not running: nothing */
	CHECK_INT(charge_uc_low, lows);
	CHECK_INT(charge_uc, 1);
	/* off 0: high throughout (duty 96 and above). */
	power_charge_pulse(3, 0);
	CHECK_STR(trace(7), "1111111");
	/* A request of 0 stops them, low, and keeps it low. */
	CHECK_INT(power_charge_request(0, &code), 0);
	CHECK_INT(charge_uc, 0);
	CHECK_STR(trace(4), "0000");
	/* A refused request (USB) stops them too. */
	CHECK_INT(power_charge_request(450, &code), 0);
	power_charge_pulse(1, 1);
	CHECK_STR(trace(4), "0101");
	interrupt(0, 0x10);
	(void)next_events();
	CHECK_INT(power_charge_request(450, &code), -EPERM);
	CHECK_INT(charge_uc, 0);
	CHECK_STR(trace(4), "0000");
	/* With the charger back after an unplug, the pulses stop at the level of the new request's
	   current. */
	interrupt(0, 0);
	(void)next_events();
	interrupt(0x01, 0);
	(void)next_events();
	CHECK_INT(power_charge_request(450, &code), 0);
	power_charge_pulse(1, 1);
	CHECK_STR(trace(2), "01");
	/* The tick stopped: the pulses end, PM_CHARGE_UC left as it is, no more samples. */
	power_tick_sampling(mask, 4, true);
	power_tick_stop();
	CHECK(!fake_charge_tick_running());
	CHECK_STR(trace(4), "1111");
	CHECK(!power_tick_wait(0));
	power_charge_pulse(0, 0); /* not running: nothing */
	CHECK_INT(charge_uc, 1);
	CHECK((regs[D1094XX_CHARGE_CONTROL] & 0x2C) == 0);
}

static uint32_t since_off(void) {
	struct hal_charge_pulse_state st;
	hal_charge_pulse_state(&st);
	return st.level ? 0 : st.since_off;
}

/* The tick knows when a steady current ends, so that no reading under it passes for a rested one. */
static void test_rest_after_steady(void) {
	CHECK_INT(power_tick_start(), 0);
	power_charge_request(0, NULL);
	fake_charge_tick(1000);
	CHECK(since_off() >= 990);
	CHECK_INT(power_charge_request(400, NULL), 0);
	fake_charge_tick(50);
	CHECK_INT(since_off(), 0);
	CHECK_INT(charge_uc, 1);
	CHECK_INT(power_charge_request(0, NULL), 0);
	CHECK_INT(charge_uc, 0);
	fake_charge_tick(3);
	CHECK_INT(since_off(), 3);
	power_charge_request(0, NULL);
	fake_charge_tick(1);
	CHECK_INT(since_off(), 4);
}

static void test_end(void) {
	unsigned int code;

	reset_pmic();
	interrupt(0, 0);
	(void)next_events();
	interrupt(0x01, 0);
	(void)next_events();
	CHECK_INT(power_tick_start(), 0);
	CHECK_INT(power_charge_request(450, &code), 0);
	power_charge_pulse(1, 1);
	power_charge_end();
	CHECK(!fake_charge_tick_running());
	CHECK_INT(charge_uc, 0);
	/* powerd may still ask while the phone switches off. */
	CHECK_INT(power_charge_request(450, &code), -EPERM);
	CHECK_INT(power_tick_start(), 0);
	power_charge_pulse(1, 1);
	CHECK_STR(trace(4), "0000");
}

/* The bus fails at the start: the charger thread sets the PMIC up and gives the start reason. */
static void test_start_fails(void) {
	reset_pmic();
	regs[D1094XX_CHARGE_CONTROL] = 0x88;
	regs[D1094XX_IRQ_STATUS_1] = 0x01;
	bus_fails(2);
	CHECK_INT(power_charger_init(), 0);
	CHECK(!power_charger_known());
	CHECK_INT(power_charger(), POWER_CHARGER_NONE);
	CHECK_INT(power_start_reason(), POWER_START_NONE);
	power_charger_service();
	log_hook = NULL;
	CHECK_INT(sleeps, 2);
	CHECK_INT(failure_lines, 2); /* the start's and the thread's */
	CHECK(power_charger_known());
	CHECK_INT(regs[D1094XX_CHARGE_CONTROL], 0x80);
	CHECK_INT(regs[D1094XX_IRQ_MASK_1], 0x0A);
	CHECK_INT(regs[D1094XX_IRQ_MASK_2], 0x40);
	CHECK_INT(power_start_reason(), POWER_START_CHARGER);
	CHECK_INT(next_events(), POWER_CHARGER_EVT_CHARGER);
	interrupt(0, 0);
	CHECK_INT(next_events(), POWER_CHARGER_EVT_REMOVED);
}

/* A PMIC that isn't FW89's to write: no thread, no tries. */
static void test_start_foreign(void) {
	reset_pmic();
	i2c_error = -EPERM;
	bus_fails(1);
	alarm_start = true;
	CHECK_INT(power_charger_init(), -EPERM);
	CHECK_INT(power_start_reason(), POWER_START_ALARM);
	CHECK_INT(sem_posts, 0);
	CHECK(!power_charger_known());
	log_hook = NULL;
}

/* Without the PMIC's interrupt, or its thread, nothing would tell FW89 that the charger went. */
static void test_start_deaf(bool thread) {
	unsigned int code;
	reset_pmic();
	regs[D1094XX_IRQ_STATUS_1] = 0x01;
	irq_error = thread ? 0 : -EINVAL;
	CHECK_INT(power_charger_init(), irq_error);
	CHECK_INT(power_charger(), POWER_CHARGER_CHARGER);
	if (thread) {
		CHECK(power_charge_supported());
		power_charger_unserviced(-ENOMEM);
	}
	CHECK(!power_charge_supported());
	CHECK_INT(power_charge_request(450, &code), -EPERM);
	CHECK_INT(charge_uc, 0);
	CHECK((regs[D1094XX_CHARGE_CONTROL] & 0x07) == 0);
}

/* The RTC's alarm switched the phone on. */
static void test_start_alarm(void) {
	reset_pmic();
	alarm_start = true;
	CHECK_INT(power_charger_init(), 0);
	CHECK(power_charger_known());
	CHECK_INT(power_start_reason(), POWER_START_ALARM);
}

int main(int argc, char **argv) {
	end_held = false;
	test_eval();
	test_start();
	regs[D1094XX_IDENTIFICATION] = 0x85; /* the emulator's part, the stock's type 2 */
	i2c_fail = true;
	CHECK_INT(hal_pmic_init(), -EIO);
	CHECK_INT(hal_pmic_type(), HAL_PMIC_TYPE_NONE);
	i2c_fail = false;
	CHECK_INT(hal_pmic_init(), 0);
	CHECK_INT(hal_pmic_id(), 0x85);
	if (argc > 1) { /* power_charger_init() runs once in a process */
		if (!strcmp(argv[1], "foreign"))
			test_start_foreign();
		else if (!strcmp(argv[1], "alarm"))
			test_start_alarm();
		else if (!strcmp(argv[1], "no-interrupt"))
			test_start_deaf(false);
		else if (!strcmp(argv[1], "no-thread"))
			test_start_deaf(true);
		else
			test_start_fails();
		return check_result("test_charger start");
	}
	test_guard();
	test_runtime();
	test_request();
	test_pulse();
	test_unplug_race();
	test_rest_after_steady();
	test_end();
	return check_result("test_charger");
}
