/* SPDX-License-Identifier: MIT */
/*
 * CAPCOM1 CC5 on PM_RINGIN as the stock's PWM driver leaves it for bit 2's resource
 * (doc/hw/audio-scripts.md fact 51): pwm_configure(A04D4624) with the period 0x32 << 10 us and
 * duty 0, the timer started (capcom_pwm_start_timer A054D5C0).
 */
#include <board.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/ringin.h>
#include <pmb887x.h>

#define RMC        1u /* 26 MHz / 1 */
#define PRESCALE   10u /* T0I: a further 2^10; the stock's prescaler for the hold period */
#define TICK_HZ    (26000000u / 8u >> PRESCALE) /* the emulator's timer clock: RMC, 8, 2^T0I */
#define HOLD_US    (0x32u << 10)                /* 51200 us */
#define NOTE_US    1024u                        /* a note's period unit */

static uint32_t pin_config;
static bool held;

static unsigned period_ticks(uint32_t us) {
	uint32_t ticks = (uint32_t)((uint64_t)us * TICK_HZ / 1000000u);

	return ticks < 1u ? 1u : ticks > 0xFFFFu ? 0xFFFFu : ticks;
}

static void timer_start(uint32_t us) {
	unsigned ticks = period_ticks(us);

	hal_irqstate_t s = hal_irq_save();
	CAPCOM_T01CON(CAPCOM1_BASE) = 0;
	CAPCOM_T0(CAPCOM1_BASE) = 0x10000u - ticks;
	CAPCOM_T0REL(CAPCOM1_BASE) = 0x10000u - ticks;
	CAPCOM_T01CON(CAPCOM1_BASE) = CAPCOM_T01CON_T0R_ENABLED | (PRESCALE << CAPCOM_T01CON_T0I_SHIFT);
	hal_irq_restore(s);
}

int hal_ringin_hold(void) {
	if (held)
		return 0;
	pin_config = hal_gpio_get_config(FW89_GPIO_PM_RINGIN);
	if (CAPCOM_CLC(CAPCOM1_BASE) & MOD_CLC_DISS)
		CAPCOM_CLC(CAPCOM1_BASE) = RMC << MOD_CLC_RMC_SHIFT;
	hal_ringin_note(0);
	timer_start(HOLD_US);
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

	CAPCOM_T01CON(CAPCOM1_BASE) = 0;
	CAPCOM_CCM1(CAPCOM1_BASE) &= ~CAPCOM_CCM1_MOD5;
	hal_irq_restore(s);
}

void hal_ringin_note(unsigned int note) {
	hal_irqstate_t s = hal_irq_save();

	CAPCOM_CCM1(CAPCOM1_BASE) &= ~CAPCOM_CCM1_MOD5;
	if (note == 0) {
		hal_irq_restore(s);
		return;
	}
	/* Stock-unverified: the stock's compare mode 0 (toggle at the match); mode 3 with the match
	 * in the middle of the period gives the same square wave at the note's own frequency in the
	 * emulator (its bsp/unit/pmic-d1094xx/ringer.c). */
	unsigned ticks = period_ticks(note * NOTE_US);

	CAPCOM_T01CON(CAPCOM1_BASE) = 0;
	CAPCOM_T0(CAPCOM1_BASE) = 0x10000u - ticks;
	CAPCOM_T0REL(CAPCOM1_BASE) = 0x10000u - ticks;
	CAPCOM_CC(CAPCOM1_BASE, 5) = 0x10000u - ticks + ticks / 2u;
	CAPCOM_CCM1(CAPCOM1_BASE) = (CAPCOM_CCM1(CAPCOM1_BASE) & ~CAPCOM_CCM1_MOD5) | CAPCOM_CCM1_MOD5_MODE3;
	CAPCOM_T01CON(CAPCOM1_BASE) = CAPCOM_T01CON_T0R_ENABLED | (PRESCALE << CAPCOM_T01CON_T0I_SHIFT);
	hal_irq_restore(s);
}
