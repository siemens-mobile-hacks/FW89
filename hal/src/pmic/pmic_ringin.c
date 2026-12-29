/* SPDX-License-Identifier: MIT */
/*
 * CAPCOM1 CC5 on PM_RINGIN as the stock's PWM driver sets it (doc/hw/srt.md facts 21-23): timer 0
 * reloads every period, the compare makes the high half. Held, the pair runs at 50 Hz with no
 * compare, so the line stays low.
 */
#include <board.h>
#ifdef FW89_BOARD_CPU_PMB8875
#define FW89_REGS_PMB8875
#define RINGIN_PIN GPIO_CC_VZ /* S66 PM_RINGIN, GPIO 30 */
#else
#define RINGIN_PIN FW89_GPIO_PM_RINGIN
#endif
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/ringin.h>
#include <pmb887x.h>

#define RMC       1u /* the reset value: the module clock undivided */
#define CLC_DIV8  0x30000u
#define MODULE_HZ 26000000u
#define HOLD_HZ   50u
#define DUTY_HALF 500u /* permille */

static uint32_t pin_config;
static bool held;

/* The timer's counts per period and its prescaler T0I. The count goes in steps of 1024, as the
 * stock's does: 1900 Hz come out as 1953. */
static unsigned int period_of(unsigned int hz, uint32_t *count) {
	const uint32_t clc = CAPCOM_CLC(CAPCOM1_BASE);
	uint32_t clock = clc & CLC_DIV8 ? MODULE_HZ / 8u : MODULE_HZ;
	unsigned int prescale = 0;

	while (clock / (hz << 10) << 10 > 0x10000u) {
		clock >>= 1;
		prescale++;
	}
	if (prescale > 7u && !(clc & CLC_DIV8)) {
		prescale -= 3u;
		CAPCOM_CLC(CAPCOM1_BASE) = clc | CLC_DIV8;
	}
	*count = clock / (hz << 10) << 10;
	return prescale;
}

/* A module that is off answers every other register with a bus error. */
static void module_on(void) {
	if (CAPCOM_CLC(CAPCOM1_BASE) & MOD_CLC_DISS)
		CAPCOM_CLC(CAPCOM1_BASE) = RMC << MOD_CLC_RMC_SHIFT;
}

static void program_pwm(uint32_t count, unsigned int prescale, unsigned int duty) {
	CAPCOM_T01CON(CAPCOM1_BASE) = 0;
	CAPCOM_T0(CAPCOM1_BASE) = 0x10000u - count;
	CAPCOM_T0REL(CAPCOM1_BASE) = 0x10000u - count;
	/* Compare mode 7 for a duty, mode 0 (the channel off) for none. */
	CAPCOM_CC(CAPCOM1_BASE, 5) = 0x10000u - (uint32_t)(count * duty / 1000u);
	CAPCOM_CCM1(CAPCOM1_BASE) =
	        (CAPCOM_CCM1(CAPCOM1_BASE) & ~CAPCOM_CCM1_MOD5) | (duty ? CAPCOM_CCM1_MOD5_MODE3 : 0u);
	CAPCOM_T01CON(CAPCOM1_BASE) = CAPCOM_T01CON_T0R_ENABLED | (prescale << CAPCOM_T01CON_T0I_SHIFT);
}

static void pwm(unsigned int hz, unsigned int duty) {
	uint32_t count;

	module_on();
	unsigned int prescale = period_of(hz, &count);
	program_pwm(count, prescale, duty);
}

bool hal_ringin_held(void) {
	return held;
}

void hal_ringin_precise_note(unsigned int hz) {
	if (hz < 1000 || hz > 6000)
		return;
	hal_irqstate_t s = hal_irq_save();

	module_on();
	uint32_t clock = CAPCOM_CLC(CAPCOM1_BASE) & CLC_DIV8 ? MODULE_HZ / 8u : MODULE_HZ;
	program_pwm((clock + hz / 2u) / hz, 0, DUTY_HALF);
	hal_irq_restore(s);
}

int hal_ringin_hold(void) {
	if (held)
		return 0;
	pin_config = hal_gpio_get_config(RINGIN_PIN);
	module_on();
	hal_ringin_note(0);
	pwm(HOLD_HZ, 0);
	hal_gpio_config(RINGIN_PIN, HAL_GPIO_OUT_ALT(2));
	held = true;
	return 0;
}

void hal_ringin_release(void) {
	if (!held)
		return;
	held = false;
	hal_gpio_config(RINGIN_PIN, pin_config);
	hal_irqstate_t s = hal_irq_save();

	if (!(CAPCOM_CLC(CAPCOM1_BASE) & MOD_CLC_DISS)) {
		CAPCOM_T01CON(CAPCOM1_BASE) = 0;
		CAPCOM_CCM1(CAPCOM1_BASE) &= ~CAPCOM_CCM1_MOD5;
	}
	hal_irq_restore(s);
}

void hal_ringin_note(unsigned int hz) {
	hal_irqstate_t s = hal_irq_save();

	if (hz == 0) {
		/* An off module drives no PWM. */
		if (CAPCOM_CLC(CAPCOM1_BASE) & MOD_CLC_DISS) {
			hal_irq_restore(s);
			return;
		}
		CAPCOM_CCM1(CAPCOM1_BASE) &= ~CAPCOM_CCM1_MOD5;
		CAPCOM_CC(CAPCOM1_BASE, 5) = 0;
	} else {
		pwm(hz, DUTY_HALF);
	}
	hal_irq_restore(s);
}
