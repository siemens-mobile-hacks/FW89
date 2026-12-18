/* SPDX-License-Identifier: MIT */
/*
 * CAPCOM1 CC5 on PM_RINGIN, the stock's PWM driver (doc/hw/srt.md facts 21-22): the period and
 * the duty as capcom_pwm_compute_period (A054D2AC) and capcom_pwm_set_duty (A054D9A0) compute
 * them, the timer as capcom_pwm_start_timer (A054D5C0) starts it. The stock's PASIC starts the
 * pair at the hold period of 0x32 << 10 us with duty 0 (doc/hw/audio-scripts.md fact 51) and
 * its SRT player calls pasic_RingerControl(freq, 0, owner): period freq << 10 us, duty 500,
 * and for freq 0 the duty 0, which clears the compare mode.
 */
#include <board.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/ringin.h>
#include <pmb887x.h>

#define RMC          1u /* the reset value: the module clock undivided */
#define CLC_RMC_BITS 0x30000u /* what capcom_pwm_compute_period tests: the clock then is /8 */
#define KHZ          26000u /* the module clock, in kHz, before that /8 */
#define HOLD_NOTE    0x32u
#define DUTY_HALF    500u /* permille */

static uint32_t pin_config;
static bool held;

/* The stock's count per period and its T0I for a period in us (A054D2AC): n = period x f / 1e6
 * with f = 26 MHz / 8 / 1000 when CLC has its bits 16 and 17, else 26 MHz / 1000; while
 * n x 1024 is above 0x10000, f is halved and T0I raised. A T0I above 7 with the CLC bits clear
 * becomes T0I - 3 and the CLC gets the bits. */
static unsigned int period_of(uint32_t us, uint32_t *count) {
	uint32_t clc = CAPCOM_CLC(CAPCOM1_BASE);
	uint32_t f = (clc & CLC_RMC_BITS) ? KHZ / 8u : KHZ;
	unsigned int prescale = 0;
	uint64_t n = (uint64_t)us * f / 1000000u;

	while ((n << 10) > 0x10000u) {
		f >>= 1;
		n = (uint64_t)us * f / 1000000u;
		prescale++;
	}
	if (prescale > 7u && !(clc & CLC_RMC_BITS)) {
		prescale -= 3u;
		CAPCOM_CLC(CAPCOM1_BASE) = clc | CLC_RMC_BITS;
	}
	*count = (uint32_t)n << 10;
	return prescale;
}

/* The stock's environment of the driver: the module on, its clock bits 16 and 17 set. A module
   that is off answers every other register with a bus error. */
static void module_on(void) {
	if (CAPCOM_CLC(CAPCOM1_BASE) & MOD_CLC_DISS)
		CAPCOM_CLC(CAPCOM1_BASE) = (RMC << MOD_CLC_RMC_SHIFT) | CLC_RMC_BITS;
}

/* Also for a note without the hold: the SRT player's first note came before any (a data abort
   on T01CON in the emulator, which models the off module's bus error). */
static void pwm(uint32_t us, unsigned int duty) {
	uint32_t count;
	unsigned int prescale;

	module_on();
	prescale = period_of(us, &count);

	CAPCOM_T01CON(CAPCOM1_BASE) = 0;
	CAPCOM_T0(CAPCOM1_BASE) = 0x10000u - count;
	CAPCOM_T0REL(CAPCOM1_BASE) = 0x10000u - count;
	/* capcom_pwm_set_duty: the compare at 0x10000 - duty x count / 1000; compare mode 7 for
	 * a duty, mode 0 (the channel off) for none. */
	CAPCOM_CC(CAPCOM1_BASE, 5) = 0x10000u - (uint32_t)(count * duty / 1000u);
	CAPCOM_CCM1(CAPCOM1_BASE) = (CAPCOM_CCM1(CAPCOM1_BASE) & ~CAPCOM_CCM1_MOD5) |
	                            (duty ? CAPCOM_CCM1_MOD5_MODE3 : 0u);
	CAPCOM_T01CON(CAPCOM1_BASE) = CAPCOM_T01CON_T0R_ENABLED |
	                              (prescale << CAPCOM_T01CON_T0I_SHIFT);
}

int hal_ringin_hold(void) {
	if (held)
		return 0;
	pin_config = hal_gpio_get_config(FW89_GPIO_PM_RINGIN);
	module_on();
	hal_ringin_note(0);
	pwm(HOLD_NOTE << 10, 0);
	hal_gpio_config(FW89_GPIO_PM_RINGIN, HAL_GPIO_OUT_ALT(2));
	held = true;
	return 0;
}

void hal_ringin_release(void) {
	if (!held)
		return;
	held = false;
	hal_gpio_config(FW89_GPIO_PM_RINGIN, pin_config);
	hal_irqstate_t s = hal_irq_save();

	if (!(CAPCOM_CLC(CAPCOM1_BASE) & MOD_CLC_DISS)) {
		CAPCOM_T01CON(CAPCOM1_BASE) = 0;
		CAPCOM_CCM1(CAPCOM1_BASE) &= ~CAPCOM_CCM1_MOD5;
	}
	hal_irq_restore(s);
}

void hal_ringin_note(unsigned int note) {
	hal_irqstate_t s = hal_irq_save();

	if (note == 0) {
		/* An off module drives no PWM. */
		if (CAPCOM_CLC(CAPCOM1_BASE) & MOD_CLC_DISS) {
			hal_irq_restore(s);
			return;
		}
		CAPCOM_CCM1(CAPCOM1_BASE) &= ~CAPCOM_CCM1_MOD5;
		CAPCOM_CC(CAPCOM1_BASE, 5) = 0;
	} else {
		pwm(note << 10, DUTY_HALF);
	}
	hal_irq_restore(s);
}
