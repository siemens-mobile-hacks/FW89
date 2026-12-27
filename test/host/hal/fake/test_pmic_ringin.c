/* SPDX-License-Identifier: MIT */
/* hal/src/pmic/pmic_ringin.c on a register file: a note's word is its frequency in Hz, made with
 * the stock's arithmetic (doc/hw/srt.md facts 21-23). */
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/ringin.h>
#include <pmb887x.h>

#include "../../lib/check.h"

static uint32_t regs[0x400];

volatile uint32_t *fake_mmio32(uint32_t addr) {
	CHECK(addr >= CAPCOM1_BASE && addr < CAPCOM1_BASE + sizeof(regs));
	return &regs[(addr - CAPCOM1_BASE) / 4 % 0x400];
}

uint32_t hal_gpio_get_config(unsigned int pin) {
	(void)pin;
	return 0x1234;
}

static uint32_t pin;

void hal_gpio_config(unsigned int n, uint32_t config) {
	(void)n;
	pin = config;
}

hal_irqstate_t hal_irq_save(void) {
	return 0;
}

void hal_irq_restore(hal_irqstate_t s) {
	(void)s;
}

/* What the registers make, in tenths of a Hz, and the high time in permille. */
static unsigned int made(unsigned int *duty) {
	const uint32_t count = 0x10000u - (CAPCOM_T0REL(CAPCOM1_BASE) & 0xFFFFu);
	const unsigned int prescale = CAPCOM_T01CON(CAPCOM1_BASE) >> CAPCOM_T01CON_T0I_SHIFT & 7u;
	const uint32_t clock = 26000000u / (CAPCOM_CLC(CAPCOM1_BASE) & 0x30000u ? 8u : 1u);

	CHECK(CAPCOM_T01CON(CAPCOM1_BASE) & CAPCOM_T01CON_T0R_ENABLED);
	*duty = CAPCOM_CCM1(CAPCOM1_BASE) & CAPCOM_CCM1_MOD5
	                ? (0x10000u - CAPCOM_CC(CAPCOM1_BASE, 5)) * 1000u / count
	                : 0;
	return (unsigned int)((uint64_t)clock * 10u / count >> prescale);
}

int main(void) {
	unsigned int duty;

	CAPCOM_CLC(CAPCOM1_BASE) = MOD_CLC_DISS;
	hal_ringin_note(0); /* an off module is left alone */
	CHECK_INT(CAPCOM_CLC(CAPCOM1_BASE), MOD_CLC_DISS);
	CHECK_INT(hal_ringin_hold(), 0);
	CHECK(pin == HAL_GPIO_OUT_ALT(2));
	CHECK_INT(made(&duty) / 10, 50);
	CHECK_INT(duty, 0);

	hal_ringin_note(1900); /* the stock's first tone: 13 steps of 1024 counts */
	CHECK_INT(made(&duty), 19531);
	CHECK_INT(duty, 500);
	CHECK(!(CAPCOM_CLC(CAPCOM1_BASE) & 0x30000u));
	for (unsigned int hz = 20; hz < 4000; hz++) {
		hal_ringin_note(hz);
		const unsigned int got = made(&duty);
		unsigned int steps = 26000000u / 1024u / hz;

		while (steps > 64)
			steps /= 2;
		/* The count is cut to a step, so the note is never lower, and at most one step higher. */
		CHECK(got >= hz * 10 - 1 && got <= hz * 10 * (steps + 1) / steps + 1);
		CHECK_INT(duty, 500);
	}
	CHECK(hal_ringin_held());
	for (unsigned int hz = 1699; hz <= 5308; hz++) {
		hal_ringin_precise_note(hz);
		unsigned int got = made(&duty);
		CHECK(got + 2 + hz / 1000 >= hz * 10 && got <= hz * 10 + 2 + hz / 1000);
		CHECK(duty == 499 || duty == 500);
	}
	hal_ringin_note(0);
	CHECK(!(CAPCOM_CCM1(CAPCOM1_BASE) & CAPCOM_CCM1_MOD5));
	hal_ringin_release();
	CHECK(!hal_ringin_held());
	CHECK_INT(pin, 0x1234);
	CHECK(!(CAPCOM_T01CON(CAPCOM1_BASE) & CAPCOM_T01CON_T0R_ENABLED));
	return check_result("test_pmic_ringin");
}
