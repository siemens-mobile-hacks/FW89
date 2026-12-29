/* SPDX-License-Identifier: MIT */
/* The same crash sound on both generations. The caller owns the PMIC route. */
#include <hal/os.h>
#include <hal/ringin.h>
#include <hal/wdt.h>

#ifndef FW89_RAMBOOT
/* Farewell to the Homeland, as played by the Moscow Metro turnstile (or9xXPfx6dc, 33.71 s), an octave higher. */
static const struct {
	uint16_t hz, ms;
} melody[] = {
        {5022, 200},
        {4756, 100},
        {5022, 100},
        {5308, 200},
        {5022, 200},
        {4028, 200},
        {0, 50},
        {4028, 100},
        {3800, 100},
        {3398, 350},
};

/* Busy-waits in 10 ms slices, serving the PMIC watchdog under its lease policy. */
static void panic_wait(uint32_t us) {
	while (us > 0) {
		uint32_t slice = us < 10000u ? us : 10000u;

		hal_udelay(slice);
		us -= slice;
		hal_pmic_wdt_poll();
	}
}

void hal_ringin_crash(bool panic) {
	/* Anchor preview deadlines to the start so sleep rounding doesn't accumulate. */
	uint64_t deadline = panic ? 0 : hal_time_us();

	for (unsigned int i = 0; i < sizeof(melody) / sizeof(melody[0]); i++) {
		if (melody[i].hz)
			hal_ringin_precise_note(melody[i].hz);
		else
			hal_ringin_note(0);
		uint32_t us = melody[i].ms * 1000u;
		if (panic) {
			panic_wait(us);
		} else {
			deadline += us;
			uint64_t now = hal_time_us();
			if (now < deadline)
				hal_msleep((uint32_t)(deadline - now) / 1000u);
		}
	}
}
#endif
