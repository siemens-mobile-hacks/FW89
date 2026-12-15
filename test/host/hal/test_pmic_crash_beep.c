/* SPDX-License-Identifier: MIT */
/*
 * hal_pmic_crash_beep() and hal_pmic_key_click() on a fake bus (doc/hw/pmic.md "Crash sound"):
 * the register sequences on both paths, the waits, the watchdog served in the panic's waits, the
 * lock-free I2C path only in a panic, and nothing written in a RAM boot.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <board.h>
#include <hal/i2c.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/wdt.h>
#include <peripheral/pmic/D1094XX.h>

static int failures;

#define EXPECT(cond, ...)                                   \
	do {                                                    \
		if (!(cond)) {                                      \
			failures++;                                     \
			fprintf(stderr, "%s:%d: ", __FILE__, __LINE__); \
			fprintf(stderr, __VA_ARGS__);                   \
			fputc('\n', stderr);                            \
		}                                                   \
	} while (0)

struct event {
	char kind; /* 'P' panic write, 'W' locked write, 'U' udelay, 'S' msleep, 'D' watchdog */
	uint8_t reg, value;
	uint32_t n;
};
static struct event events[256];
static unsigned int nevents;

static void add(char kind, uint8_t reg, uint8_t value, uint32_t n) {
	if (nevents < sizeof(events) / sizeof(events[0]))
		events[nevents++] = (struct event){kind, reg, value, n};
}

int hal_i2c_write_reg_panic(uint8_t addr, uint8_t reg, uint8_t value) {
	EXPECT(addr == FW89_BOARD_PMIC_I2C_ADDR, "address 0x%02x", addr);
	add('P', reg, value, 0);
	return 0;
}

int hal_pmic_write(uint8_t reg, uint8_t value) {
	add('W', reg, value, 0);
	return 0;
}

static uint8_t mono = 0x02; /* I2S to the loudspeaker: the stock's 0x0A while playing */

int hal_pmic_read(uint8_t reg, uint8_t *value) {
	EXPECT(reg == D1094XX_MONO_CONTROL, "read 0x%02x", reg);
	add('R', reg, mono, 0);
	*value = mono;
	return 0;
}

void hal_udelay(uint32_t us) {
	add('U', 0, 0, us);
}

void hal_msleep(uint32_t ms) {
	add('S', 0, 0, ms);
}

bool hal_pmic_wdt_poll(void) {
	add('D', 0, 0, 0);
	return false;
}

/* The writes in order and the time waited after each, in us. */
static unsigned int writes(char kind, uint8_t (*w)[2], uint32_t *wait) {
	unsigned int n = 0;

	for (unsigned int i = 0; i < nevents; i++) {
		const struct event *e = &events[i];

		if (e->kind == 'R')
			continue;
		if (e->kind == kind) {
			w[n][0] = e->reg;
			w[n][1] = e->value;
			wait[n++] = 0;
		} else if (n > 0 && e->kind == 'U') {
			wait[n - 1] += e->n;
		} else if (n > 0 && e->kind == 'S') {
			wait[n - 1] += e->n * 1000u;
		}
		EXPECT(e->kind == kind || e->kind == 'U' || e->kind == 'S' || e->kind == 'D',
		        "a '%c' event on the '%c' path", e->kind, kind);
	}
	return n;
}

static const uint8_t expected[][2] = {
        {D1094XX_AMPLIFIER_GAIN_2, 0x24},
        {D1094XX_TONE_CONTROL, 0x2F},
        {D1094XX_MONO_CONTROL, 0x00},
        {D1094XX_MONO_CONTROL, 0x08},
        {D1094XX_MONO_CONTROL, 0x00},
        {D1094XX_MONO_CONTROL, 0x08},
};
static const uint32_t expected_wait[] = {0, 0, 0, 150000, 0, 150000};
#define NEXPECTED (sizeof(expected) / sizeof(expected[0]))

/* The stock's key press (fact 39): 0x44 = 0x62, 0x46 = 0x67, and KEY_CLICK_EN over MONO_CONTROL. */
static __attribute__((unused)) void check_key_click(char kind) {
	static const uint8_t key[][2] = {
	        {D1094XX_AMPLIFIER_GAIN_2, 0x62},
	        {D1094XX_TONE_CONTROL, 0x67},
	        {D1094XX_MONO_CONTROL, 0x02 | D1094XX_MONO_CONTROL_KEY_CLICK_EN},
	};
	uint8_t w[64][2];
	uint32_t wait[64];
	unsigned int n;

	nevents = 0;
	EXPECT(hal_pmic_key_click() == 0, "key click failed");
	n = writes(kind, w, wait);
	EXPECT(n == 3, "key click: %u writes", n);
	for (unsigned int i = 0; i < n && i < 3; i++) {
		EXPECT(w[i][0] == key[i][0] && w[i][1] == key[i][1], "key click write %u: 0x%02x = 0x%02x",
		        i, w[i][0], w[i][1]);
		EXPECT(wait[i] == 0, "key click: a wait after write %u", i);
	}
	mono = 0;
	nevents = 0;
	EXPECT(hal_pmic_key_click() == 0, "key click at rest failed");
	n = writes(kind, w, wait);
	EXPECT(n == 3 && w[2][1] == D1094XX_MONO_CONTROL_KEY_CLICK_EN, "at rest: 0x%02x = 0x%02x",
	        n > 2 ? w[2][0] : 0, n > 2 ? w[2][1] : 0);
}

static __attribute__((unused)) void check(char kind) {
	uint8_t w[64][2];
	uint32_t wait[64], total = 0;
	unsigned int n = writes(kind, w, wait);

	EXPECT(n == NEXPECTED, "'%c': %u writes", kind, n);
	for (unsigned int i = 0; i < n && i < NEXPECTED; i++) {
		EXPECT(w[i][0] == expected[i][0] && w[i][1] == expected[i][1],
		        "'%c' write %u: 0x%02x = 0x%02x", kind, i, w[i][0], w[i][1]);
		EXPECT(wait[i] == expected_wait[i], "'%c' wait after %u: %u us", kind, i,
		        (unsigned int)wait[i]);
		total += wait[i];
	}
	EXPECT(total <= 500000u, "'%c' lasts %u us", kind, (unsigned int)total);
}

int main(void) {
#ifdef FW89_RAMBOOT
	EXPECT(hal_pmic_crash_beep(true) == -EPERM, "RAM boot: panic beep not refused");
	EXPECT(hal_pmic_crash_beep(false) == -EPERM, "RAM boot: command beep not refused");
	EXPECT(nevents == 0, "RAM boot: %u events", nevents);
#else
	unsigned int polls = 0;


	EXPECT(hal_pmic_crash_beep(true) == 0, "panic beep failed");
	check('P');
	for (unsigned int i = 0; i < nevents; i++) {
		EXPECT(events[i].kind != 'U' || events[i].n <= 10000u, "a %u us busy wait",
		        (unsigned int)events[i].n);
		polls += events[i].kind == 'D';
	}
	EXPECT(polls >= 30, "watchdog polled %u times in 300 ms", polls);

	nevents = 0;
	EXPECT(hal_pmic_crash_beep(false) == 0, "command beep failed");
	check('W');
	check_key_click('W');
#endif
	if (failures == 0)
		printf("test_pmic_crash_beep: ok\n");
	return failures == 0 ? 0 : 1;
}
