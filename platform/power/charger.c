/* SPDX-License-Identifier: MIT */
/* Charger detection and the start reason on the phone (doc/hw/charging.md, "FW89"). */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/charge_tick.h>
#include <hal/keypad.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <platform/power.h>

#define QUEUE_LEN 8u

static hal_mutex_t lock;
/* The charger's state against the output: written, shadow and PM_CHARGE_UC. Taken before lock. */
static hal_mutex_t output;
static hal_sem_t irq_sem;
static hal_sem_t queued;
static struct power_charger_event queue[QUEUE_LEN];
static unsigned int head, count;
static enum power_charger state = POWER_CHARGER_NONE;
static enum power_start start = POWER_START_NONE;
static bool known;
static bool started;
static bool ended; /* power_charge_end(): no charging until the reset */
static unsigned int written; /* the code last written to CHARGE_CONTROL, 0 none */
static uint8_t shadow;      /* the S75's and S68's: the value last written (fact 66) */
static int fake;

/* Where charging isn't supported the phone may run without power_charger_init(). */
static void output_lock(void) {
	if (started)
		hal_mutex_lock(&output);
}

static void output_unlock(void) {
	if (started)
		hal_mutex_unlock(&output);
}

static void push(uint32_t events, enum power_charger now) {
	bool post = false;

	hal_mutex_lock(&lock);
	if (count == QUEUE_LEN) {
		head = (head + 1) % QUEUE_LEN;
		count--;
	} else {
		post = true;
	}
	queue[(head + count) % QUEUE_LEN] = (struct power_charger_event){events, now};
	count++;
	hal_mutex_unlock(&lock);
	if (post)
		hal_sem_post(&queued);
}

static void evaluate(uint8_t s1, uint8_t s2) {
	output_lock();
	hal_mutex_lock(&lock);
	uint32_t ev = power_charger_eval(&state, s1, s2);
	enum power_charger now = state;
	hal_mutex_unlock(&lock);
	if (ev & POWER_CHARGER_EVT_REMOVED) {
		/* The stock's state 3 refuses every current until the charger is reported again, and its
		   battery machine stops: the current goes off at once, the pulses with it (fact 77). */
		written = 0;
		shadow = 0;
		hal_charge_pulse(0, 0);
		hal_pmic_charge_uc_low();
	}
	output_unlock();

	if (ev == 0)
		return;
	hal_log(ev & ~(POWER_CHARGER_EVT_CHARGER | POWER_CHARGER_EVT_USB | POWER_CHARGER_EVT_REMOVED)
	                ? HAL_LOG_WARN
	                : HAL_LOG_INFO,
	        "charger: %s, events 0x%02lx (status 0x%02x 0x%02x)", power_charger_name(now),
	        (unsigned long)ev, s1, s2);
	if (ev & POWER_CHARGER_EVT_CLEAR_BIT3) {
		int ret = hal_pmic_charge_bit3_clear();
		if (ret < 0)
			hal_log(HAL_LOG_ERR, "charger: clearing CHARGE_CONTROL bit 3 failed (%d)", ret);
	}
	push(ev, now);
	if (ev & POWER_CHARGER_EVT_OVERTEMP) {
		hal_log(HAL_LOG_ERR, "charger: PMIC overtemperature, switching off");
		power_off();
	}
}

static void pmic_irq(void *arg) {
	(void)arg;
	hal_sem_post(&irq_sem);
}

int power_charger_init(void) {
	if (started)
		return known ? 0 : -1;
	started = true;
	hal_mutex_init(&lock);
	hal_mutex_init(&output);
	hal_sem_init(&irq_sem, 0);
	hal_sem_init(&queued, 0);

	bool key = hal_keypad_end_held();
	hal_pmic_charge_uc_low();
	int ret = hal_pmic_init();
#ifndef FW89_RAMBOOT
	/* RAM-boot images never write CHARGE_CONTROL (D38); bit 3 is clear after reset. */
	if (ret == 0)
		ret = hal_pmic_charge_bit3_clear();
#endif
	if (ret == 0)
		ret = hal_pmic_irq_masks_init();
	/* Attached before the status is read, as the stock does (sgold-s66-charging.md facts 1-2): the
	   line stays high until the read, so an event in between would raise no later edge. */
	int irq = ret == 0 ? hal_pmic_irq_attach(pmic_irq, NULL) : 0;
	uint8_t status[2];
	if (ret == 0)
		ret = hal_pmic_irq_status(status);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "charger: PMIC set-up failed (%d), charger unknown", ret);
		start = power_start_decide(false, key, POWER_CHARGER_NONE);
		return ret;
	}
	known = true;
	evaluate(status[0], status[1]);
	start = power_start_decide(false, key, power_charger());
	hal_log(HAL_LOG_INFO, "charger: %s at start, start reason %s",
	        power_charger_name(power_charger()), power_start_name(start));
	if (irq < 0)
		hal_log(HAL_LOG_ERR, "charger: PMIC interrupt failed (%d)", irq);
	return irq;
}

void power_charger_service(void) {
	uint8_t status[2];

	hal_sem_wait(&irq_sem);
	int ret = hal_pmic_irq_status(status);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "charger: status read failed (%d)", ret);
		return;
	}
	evaluate(status[0], status[1]);
}

bool power_charger_known(void) {
	return known;
}

enum power_charger power_charger(void) {
	if (!started)
		return POWER_CHARGER_NONE;
	hal_mutex_lock(&lock);
	enum power_charger now = state;
	hal_mutex_unlock(&lock);
	return now;
}

bool power_charger_wait(struct power_charger_event *ev, uint32_t timeout_ms) {
	if (!started || !hal_sem_timedwait(&queued, timeout_ms))
		return false;
	hal_mutex_lock(&lock);
	*ev = queue[head];
	head = (head + 1) % QUEUE_LEN;
	count--;
	hal_mutex_unlock(&lock);
	return true;
}

enum power_start power_start_reason(void) {
	return start;
}

bool power_charge_supported(void) {
#ifdef FW89_RAMBOOT
	return false;
#else
	return fw89_board()->charge_enabled;
#endif
}

unsigned int power_charge_pulse_ms(void) {
	return fw89_board()->charge_pulse_ms;
}

void power_charger_fake(int s) {
	output_lock();
	fake = s;
	written = 0;
	shadow = 0;
	output_unlock();
}

int power_tick_start(void) {
	return hal_charge_tick_start();
}

void power_tick_stop(void) {
	hal_charge_tick_stop();
}

bool power_tick_wait(uint32_t timeout_ms) {
	return hal_charge_tick_wait(NULL, timeout_ms);
}

void power_tick_sampling(const uint32_t *mask, unsigned int lap, bool on) {
	hal_charge_tick_sampling(mask, lap, on);
}

void power_charge_pulse(unsigned int on, unsigned int off) {
	output_lock();
	if (ended)
		on = 0;
	if (on != 0) {
		if (written != 0) /* else the charger went after the request */
			hal_charge_pulse(on, off);
	} else {
		struct hal_charge_pulse_state st;
		hal_charge_pulse_state(&st);
		if (st.running)
			hal_charge_pulse_stop(written != 0); /* the request's level: high after a current */
	}
	output_unlock();
}

static int request(unsigned int ma, unsigned int *code_out) {
	unsigned int code = power_charge_code(ma);
	uint8_t clear, set;

	if (code_out)
		*code_out = code;
	if (code == 0) {
		hal_charge_pulse(0, 0);
		hal_pmic_charge_uc_low();
		return 0;
	}
	enum power_charger now = fake ? (enum power_charger)fake : power_charger();
	/* USB needs the USB stack's negotiation, which FW89 doesn't have (D98). */
	if (ended || !power_charge_supported() || now != POWER_CHARGER_CHARGER ||
	        !power_charge_bits(code, now, &clear, &set)) {
		hal_charge_pulse(0, 0);
		hal_pmic_charge_uc_low();
		return -EPERM;
	}
	if (code != written) {
		uint8_t v = 0;
		int ret;
		if (fw89_board()->charge_single_write) {
			/* One plain write of the value their stock computes from its shadow (fact 66). */
			v = (uint8_t)((shadow & ~clear) | set);
			ret = hal_pmic_charge_write(v, &v);
		} else {
			ret = hal_pmic_charge_current(clear, set, &v);
		}
		shadow = v;
		if (ret < 0) {
			written = 0;
			shadow = 0;
			hal_charge_pulse(0, 0);
			hal_pmic_charge_uc_low();
			hal_log(HAL_LOG_ERR, "charger: code %u failed (%d)", code, ret);
			return ret;
		}
		written = code;
		hal_log(HAL_LOG_INFO, "charger: code %u CHARGE_CONTROL 0x%02x", code, v);
	}
	struct hal_charge_pulse_state st;
	hal_charge_pulse_state(&st);
	if (!st.running)
		hal_pmic_charge_uc_high(); /* else the pulses own PM_CHARGE_UC */
	return 0;
}

int power_charge_request(unsigned int ma, unsigned int *code_out) {
	output_lock();
	int ret = request(ma, code_out);
	output_unlock();
	return ret;
}

void power_charge_end(void) {
	output_lock();
	ended = true;
	written = 0;
	hal_charge_tick_stop();
	hal_charge_pulse(0, 0);
	hal_pmic_charge_uc_low();
	output_unlock();
}
