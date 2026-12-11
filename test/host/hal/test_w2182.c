/* SPDX-License-Identifier: MIT */
/*
 * hal/w2182's sequences (hal/src/w2182/w2182_seq.c) against the stock S75's, write by write, on a
 * recorded bus: pins, MMICIF, the W2182 window and the waits. The expected lists are the facts
 * of doc/hw/w2182.md, not the code's own tables.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <hal/w2182.h>

#include "../lib/check.h"
#include "w2182-internal.h"

#define MAX_EVENTS 512

static char events[MAX_EVENTS][48];
static int n_events;
static uint32_t mmicif[0x100 / 4];
static uint32_t bus_regs[0x1000 / 4];
static uint32_t bus_cmd;
static int bus_state; /* 0 idle, 1 command latched (write expects data) */
static uint32_t chip_id = HAL_W2182_CHIP_ID;
static bool never_ready;
static bool gpio3_stuck_high;
static uint64_t now_us;

static void ev(const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	if (n_events < MAX_EVENTS)
		vsnprintf(events[n_events++], sizeof(events[0]), fmt, ap);
	va_end(ap);
}

static void pin_config(unsigned int pin, uint32_t config) {
	ev("pin %u = %04x", pin, config);
}

static void pin_write(unsigned int pin, bool high) {
	ev("pin %u %s", pin, high ? "high" : "low");
}

static void clk32(bool on) {
	ev("clk32 %s", on ? "on" : "off");
}

static uint32_t mmicif_read(uint32_t off) {
	return mmicif[off / 4];
}

static void mmicif_write(uint32_t off, uint32_t value) {
	mmicif[off / 4] = value;
	ev("mmicif %02x = %08x", off, value);
}

static void bus_write16(uint32_t off, uint16_t value) {
	ev("bus16 %05x = %04x", off, value);
	bus_state = 0;
}

static uint16_t bus_read16(uint32_t off) {
	(void)off;
	now_us += 1;
	return never_ready ? 0 : W2182_BUS_READY;
}

static void bus_write32(uint32_t off, uint32_t value) {
	ev("bus32 %05x = %08x", off, value);
	if (bus_state == 0) {
		bus_cmd = value;
		bus_state = 1;
	} else {
		uint32_t reg = bus_cmd - W2182_BUS_REG_CMD;
		if (gpio3_stuck_high && reg == HAL_W2182_REG_GPIO_0_15)
			value |= HAL_W2182_GPIO3_LEVEL;
		bus_regs[reg / 4] = value;
		bus_state = 0;
	}
}

static uint32_t bus_read32(uint32_t off) {
	(void)off;
	uint32_t reg = bus_cmd - W2182_BUS_REG_CMD;
	ev("bus32 read %05x", reg);
	return reg == 0 ? chip_id : bus_regs[reg / 4];
}

static void sleep_ms(uint32_t ms) {
	ev("wait %u ms", ms);
	now_us += ms * 1000u;
}

static uint64_t time_us(void) {
	return now_us;
}

static const struct w2182_io io = {
        .pin_config = pin_config,
        .pin_write = pin_write,
        .clk32 = clk32,
        .mmicif_read = mmicif_read,
        .mmicif_write = mmicif_write,
        .bus_write16 = bus_write16,
        .bus_read16 = bus_read16,
        .bus_write32 = bus_write32,
        .bus_read32 = bus_read32,
        .sleep_ms = sleep_ms,
        .time_us = time_us,
};

static void reset(void) {
	n_events = 0;
	memset(mmicif, 0, sizeof(mmicif));
	memset(bus_regs, 0, sizeof(bus_regs));
	mmicif[0] = 0x00000003; /* MMICIF_CLC after reset in the stock trace (doc/hw/w2182.md fact 4) */
	bus_state = 0;
	chip_id = HAL_W2182_CHIP_ID;
	never_ready = false;
	gpio3_stuck_high = false;
}

static void expect(const char *const *want, int n, int from) {
	CHECK(n_events >= from + n);
	for (int i = 0; i < n && from + i < n_events; i++)
		CHECK_STR(events[from + i], want[i]);
}

/* doc/hw/w2182.md facts 3-7 and 26 (v40 A02AE9EC, A02AEDC0, A02AF36C, A02AEC40). */
static const char *const power_up[] = {
        "pin 89 = 0500",
        "pin 112 = 0500",
        "pin 87 = 0500",
        "pin 113 = 0500",
        "clk32 on",
        "mmicif 00 = 00010102",
        "mmicif 08 = 00000001",
        "mmicif 2c = 02000000",
        "mmicif 44 = 00000040",
        "mmicif 48 = 0400090a",
        "mmicif 4c = 00000000",
        "mmicif 50 = 1f1f1f00",
        "mmicif 54 = 09000200",
        "mmicif 78 = 000000ff",
        "mmicif 70 = 000000ff",
        "mmicif 80 = 00000000",
        "mmicif 44 = 00000140",
        "pin 89 low",
        "pin 112 high",
        "pin 87 low",
        "wait 19 ms",
        "pin 89 high",
        "wait 19 ms",
        "pin 90 = 0002",
        "pin 63 = 0003",
        "pin 25 = 0030",
        "pin 26 = 0030",
        "pin 96 = 0030",
        "pin 97 = 0030",
        "pin 98 = 0030",
        "pin 86 = a003",
        "pin 87 low",
        "wait 19 ms",
        "pin 78 = 0033",
        "pin 79 = 0033",
        "pin 80 = 0033",
        "pin 81 = 0033",
        "pin 82 = 0033",
        "pin 83 = 0033",
        "pin 84 = 0033",
        "pin 85 = 0033",
        "pin 24 = 0033",
        "pin 30 = 0033",
        "pin 23 = 0033",
        "pin 91 = 0033",
        "pin 92 = 0033",
        "pin 93 = 0033",
        "pin 94 = 0033",
        "pin 95 = 0033",
        "bus16 f0000 = 0000",
        "bus32 00000 = 00010000",
        "bus32 read 00000",
};
#define N_POWER_UP ((int)(sizeof(power_up) / sizeof(power_up[0])))

/* Fact 13 (v40 A038B3B8): the GPIO block, then FW89's read-back of 0x41C and 0x420. */
static const char *const gpio_safe[] = {
        "bus16 20000 = 0000",
        "bus32 00000 = 0001041c",
        "bus32 00000 = 02080000",
        "bus16 20000 = 0000",
        "bus32 00000 = 00010420",
        "bus32 00000 = 00060000",
        "bus16 20000 = 0000",
        "bus32 00000 = 00010424",
        "bus32 00000 = 000013f7",
        "bus16 20000 = 0000",
        "bus32 00000 = 0001042c",
        "bus32 00000 = 00000008",
        "bus16 20000 = 0000",
        "bus32 00000 = 00010428",
        "bus32 00000 = 003c0000",
        "bus16 20000 = 0000",
        "bus32 00000 = 00010830",
        "bus32 00000 = 00010000",
        "bus16 20000 = 0000",
        "bus32 00000 = 00010834",
        "bus32 00000 = 0000ff02",
        "bus16 20000 = 0000",
        "bus32 00000 = 00010838",
        "bus32 00000 = 003c0000",
        "bus16 20000 = 0000",
        "bus32 00000 = 0001041c",
        "bus32 read 0041c",
        "bus16 20000 = 0000",
        "bus32 00000 = 00010420",
        "bus32 read 00420",
};

/* Facts 9-10 and 26 (v40 A02AEF98, A02AED38; the stock's CLK32 off after a failed id). */
static const char *const power_down[] = {
        "pin 78 = c100",
        "pin 79 = c100",
        "pin 80 = c100",
        "pin 81 = c100",
        "pin 82 = c100",
        "pin 83 = c100",
        "pin 84 = c100",
        "pin 85 = c100",
        "pin 24 = a100",
        "pin 30 = c100",
        "pin 23 = c100",
        "pin 91 = c100",
        "pin 92 = c100",
        "pin 93 = c100",
        "pin 94 = c100",
        "pin 95 = c100",
        "pin 87 high",
        "pin 89 low",
        "wait 14 ms",
        "pin 89 high",
        "wait 14 ms",
        "pin 112 low",
        "wait 14 ms",
        "pin 89 low",
        "clk32 off",
};

static void test_power_up(void) {
	uint32_t id = 0;

	reset();
	CHECK_INT(w2182_seq_power_up(&io, &id), 0);
	CHECK_INT(id, HAL_W2182_CHIP_ID);
	expect(power_up, N_POWER_UP, 0);
	CHECK_INT(n_events, N_POWER_UP + 1);
	CHECK_STR(events[N_POWER_UP], "mmicif 44 = 00000158");
}

static void test_wrong_id(void) {
	uint32_t id = 0;

	reset();
	chip_id = 0xFFFFFFFF;
	CHECK_INT(w2182_seq_power_up(&io, &id), -ENODEV);
	CHECK_INT(id, 0xFFFFFFFF);
	CHECK_INT(n_events, N_POWER_UP);
}

static void test_timeout(void) {
	uint32_t id = 1;

	reset();
	never_ready = true;
	CHECK_INT(w2182_seq_power_up(&io, &id), -ETIMEDOUT);
	CHECK_INT(id, 0);
	CHECK_INT(n_events, N_POWER_UP - 1); /* no data read after the time-out */
}

static void test_gpio_safe(void) {
	uint32_t lo = 0, hi = 0;

	reset();
	CHECK_INT(w2182_seq_gpio_safe(&io, &lo, &hi), 0);
	expect(gpio_safe, (int)(sizeof(gpio_safe) / sizeof(gpio_safe[0])), 0);
	CHECK_INT(n_events, (int)(sizeof(gpio_safe) / sizeof(gpio_safe[0])));
	CHECK_INT(lo, 0x02080000);
	CHECK_INT(hi, 0x00060000);

	reset();
	gpio3_stuck_high = true;
	CHECK_INT(w2182_seq_gpio_safe(&io, &lo, &hi), -EIO);
	CHECK_INT(lo, 0x02080008);

	reset();
	never_ready = true;
	CHECK_INT(w2182_seq_gpio_safe(&io, &lo, &hi), -ETIMEDOUT);
}

static void test_power_down(void) {
	reset();
	w2182_seq_power_down(&io);
	expect(power_down, (int)(sizeof(power_down) / sizeof(power_down[0])), 0);
	CHECK_INT(n_events, (int)(sizeof(power_down) / sizeof(power_down[0])));
}

/* D46: either set up with GPIO3 read back held low, or powered down again (facts 9-10). */
static void test_hold_flash_off(void) {
	struct hal_w2182_report r;
	const int n_gpio = (int)(sizeof(gpio_safe) / sizeof(gpio_safe[0]));
	const int n_down = (int)(sizeof(power_down) / sizeof(power_down[0]));

	reset();
	CHECK_INT(w2182_seq_hold_flash_off(&io, &r), 0);
	CHECK_INT(r.power_up, 0);
	CHECK_INT(r.gpio, 0);
	CHECK_INT(r.id, HAL_W2182_CHIP_ID);
	CHECK_INT(r.gpio_0_15, 0x02080000);
	CHECK_INT(r.gpio_16_31, 0x00060000);
	expect(power_up, N_POWER_UP, 0);
	expect(gpio_safe, n_gpio, N_POWER_UP + 1);
	CHECK_INT(n_events, N_POWER_UP + 1 + n_gpio); /* nothing after the read-back */

	reset();
	gpio3_stuck_high = true;
	CHECK_INT(w2182_seq_hold_flash_off(&io, &r), -EIO);
	CHECK_INT(r.power_up, 0);
	CHECK_INT(r.gpio_0_15, 0x02080008);
	expect(power_down, n_down, N_POWER_UP + 1 + n_gpio);
	CHECK_INT(n_events, N_POWER_UP + 1 + n_gpio + n_down);

	reset();
	chip_id = 0xFFFFFFFF;
	CHECK_INT(w2182_seq_hold_flash_off(&io, &r), -ENODEV);
	CHECK_INT(r.power_up, -ENODEV);
	CHECK_INT(r.gpio, -ENODEV);
	CHECK_INT(r.id, 0xFFFFFFFF);
	CHECK_INT(r.gpio_0_15, 0);
	expect(power_down, n_down, N_POWER_UP);
	CHECK_INT(n_events, N_POWER_UP + n_down);

	reset();
	never_ready = true;
	CHECK_INT(w2182_seq_hold_flash_off(&io, &r), -ETIMEDOUT);
	CHECK_INT(r.power_up, -ETIMEDOUT);
	CHECK_INT(r.gpio, -ENODEV);
	CHECK_INT(r.id, 0);
	expect(power_down, n_down, N_POWER_UP - 1);
	CHECK_INT(n_events, N_POWER_UP - 1 + n_down);
}

static void test_allow_list(void) {
	CHECK(w2182_write_allowed(0x41C, 0x02080000));
	CHECK(w2182_write_allowed(0x838, 0x003C0000));
	CHECK(!w2182_write_allowed(0x41C, 0x02080008)); /* GPIO3 high */
	CHECK(!w2182_write_allowed(0x85C, 0x20000000)); /* flash routed to GPIO3 */
}

static void test_frames(void) {
	CHECK_INT(W2182_FRAMES_MS(3), 14);
	CHECK_INT(W2182_FRAMES_MS(4), 19);
}

int main(void) {
	test_frames();
	test_power_up();
	test_wrong_id();
	test_timeout();
	test_gpio_safe();
	test_power_down();
	test_hold_flash_off();
	test_allow_list();
	return check_result("test_w2182");
}
