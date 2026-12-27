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
static uint32_t bus_regs[0x2400 / 4];
static uint32_t bus_cmd;
static int bus_state; /* 0 idle, 1 command latched (write expects data) */
static uint32_t chip_id = HAL_W2182_CHIP_ID;
static bool never_ready;
/* The time_us() call that comes back past the deadline, the chip ready meanwhile (0: none). */
static int held_off_at;
static int time_calls;
static bool gpio3_stuck_high;
static bool needs_44_bits; /* the stock's chip at hand-over (doc/hw/w2182.md fact 58) */
static uint64_t now_us;
static uint8_t index_regs[0x20];
static unsigned int index_sel;
static bool strap_a, strap_b;
/* Register writes only ("w 41c = 02080000", "i 05 = 11"), for the longer sequences. */
static char writes[64][24];
static int n_writes;

static void wlog(const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	if (n_writes < 64)
		vsnprintf(writes[n_writes++], sizeof(writes[0]), fmt, ap);
	va_end(ap);
}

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
	index_sel = (value & 0xFu) | ((value >> 3) & 0x10u);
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
		wlog("w %03x = %08x", reg, value);
	}
}

static uint32_t bus_read32(uint32_t off) {
	(void)off;
	uint32_t reg = bus_cmd - W2182_BUS_REG_CMD;
	ev("bus32 read %05x", reg);
	if (reg == 0x490) {
		/* The strap's input follows the panel port's drive (doc/hw/w2182.md fact 38). */
		bool level = bus_regs[0x48C / 4] == 0x80400000u ? strap_a : strap_b;
		return level ? 1u << 18 : 0;
	}
	/* Without MMICIF 0x44's 0x18 (fact 7) the owner's chip decoded only address bits 0-2. */
	if (needs_44_bits && (mmicif[W2182_MMICIF_44 / 4] & 0x18u) != 0x18u)
		reg &= 7u;
	return reg == 0 ? chip_id : bus_regs[reg / 4];
}

static void bus_write8(uint32_t off, uint8_t value) {
	ev("bus8 %05x = %02x", off, value);
	index_regs[index_sel] = value;
	wlog("i %02x = %02x", index_sel, value);
}

static uint8_t bus_read8(uint32_t off) {
	ev("bus8 read %05x", off);
	return index_regs[index_sel];
}

static void sleep_ms(uint32_t ms) {
	ev("wait %u ms", ms);
	now_us += ms * 1000u;
}

static uint64_t time_us(void) {
	if (held_off_at != 0 && ++time_calls == held_off_at) {
		now_us += 2 * W2182_BUS_TIMEOUT_US;
		never_ready = false;
	}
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
        .bus_write8 = bus_write8,
        .bus_read8 = bus_read8,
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
	held_off_at = 0;
	time_calls = 0;
	gpio3_stuck_high = false;
	memset(index_regs, 0, sizeof(index_regs));
	index_regs[4] = 0x01;
	index_regs[5] = 0x11;
	index_regs[0xD] = 0x03;
	index_sel = 0;
	strap_a = strap_b = false;
	n_writes = 0;
	/* Fact 36: the registers the sequences read-modify-write, as the owner's S75 read them. */
	bus_regs[0x040 / 4] = 0x00880000;
	bus_regs[0x408 / 4] = 0x0000FFFF;
	bus_regs[0x410 / 4] = 0x00AAA002;
	bus_regs[0x028 / 4] = 0x00002380;
	bus_regs[0x018 / 4] = 0x31882900;
	bus_regs[0x024 / 4] = 0x00038220;
	bus_regs[0x19C / 4] = 0x0FFF0000;
	bus_regs[0x1C4 / 4] = 0x0000000F;
	bus_regs[0x03C / 4] = 0x08000080;
	bus_regs[0x1DA4 / 4] = 0x07800183;
	bus_regs[0x1DA8 / 4] = 0x07000183;
	bus_regs[0x23E8 / 4] = 0x00000003;
}

static void expect_writes(const char *const *want, int n) {
	CHECK_INT(n_writes, n);
	for (int i = 0; i < n && i < n_writes; i++)
		CHECK_STR(writes[i], want[i]);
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

/* A thread held off past the deadline while the chip got ready still reads the id. */
static void test_held_off(void) {
	uint32_t id = 0;

	reset();
	never_ready = true;
	held_off_at = 2; /* the first look's time: the wait's start is the first call */
	CHECK_INT(w2182_seq_power_up(&io, &id), 0);
	CHECK_INT(id, HAL_W2182_CHIP_ID);
	CHECK_INT(time_calls, 2);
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

/* Facts 37-38 (v40 A038DEB4, A035D248-A035D4D4). */
static const char *const panel_detect[] = {
        "i 0d = 02",
        "w 040 = 00c80000",
        "w 058 = 00000004",
        "i 07 = 0e",
        "w 408 = 00000000",
        "w 40c = 00000000",
        "w 410 = 00004000",
        "w 470 = 00800000",
        "w 48c = 80400000",
        "w 48c = 80500000",
        "w 408 = 0000ffff",
        "w 40c = 00000000",
        "w 410 = 00aaa002",
        "w 470 = 00000000",
        "w 48c = 00000000",
        "w 494 = 00000000",
};

static void test_panel_detect(void) {
	static const struct {
		bool a, b;
		int type;
	} cases[] = {
	        {true, true, HAL_W2182_PANEL_SSD1286},
	        {false, true, HAL_W2182_PANEL_LR38826A},
	        {false, false, HAL_W2182_PANEL_PCF8882},
	        {true, false, HAL_W2182_PANEL_UNKNOWN},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		struct hal_w2182_panel p = {0};

		reset();
		strap_a = cases[i].a;
		strap_b = cases[i].b;
		CHECK_INT(w2182_seq_panel_detect(&io, &p), 0);
		CHECK_INT(p.type, cases[i].type);
		CHECK_INT(p.a, cases[i].a);
		CHECK_INT(p.b, cases[i].b);
		expect_writes(panel_detect, (int)(sizeof(panel_detect) / sizeof(panel_detect[0])));
	}
	/* The two 20 ms waits, each after the drive change. */
	int waits = 0;
	for (int i = 0; i < n_events; i++)
		waits += strcmp(events[i], "wait 20 ms") == 0;
	CHECK_INT(waits, 2);
}

/* Fact 39 (v40 A038BA44-A038BC0C). */
static void test_panel_reset_release(void) {
	static const char *const want[] = {"w 48c = 00400000", "w 494 = 00400000", "w 470 = 00000000"};

	reset();
	w2182_seq_panel_reset_release(&io);
	expect_writes(want, 3);
}

/* Facts 44-46: the stock's writes in its order, on fact 36's reset values (the stock trace's
 * results). */
static void test_stages(void) {
	static const char *const port[] = {"w 400 = 00000003", "w 404 = 00808080",
	        "w 408 = 00f000ff", "w 40c = 0003ff00", "w 410 = 00a160f1", "w 414 = 000b40f1",
	        "w 418 = 00000000"};
	static const char *const setup[] = {"w 144 = 00000000", "w 058 = 00000000",
	        "w 1a4 = 00007800", "w 23e8 = 00000401", "w 158 = 00000244", "w 20a8 = 1fff1fff",
	        "w 5c4 = 000c0000", "w 107c = 00000001", "w 127c = 00000001", "w 03c = 08000000",
	        "w 1c4 = 0000000c", "w 1da4 = 00800183", "w 1da8 = 00000183", "w 19c = 1ffd1003",
	        "w 19c = 3fdd3033", "w 19c = 7ddd7333", "w 058 = 00000200"};
	static const char *const r7c0[] = {"w 7c0 = 00000019", "w 7c0 = 00000079"};
	static const char *const clk[] = {"w 028 = 32002083", "w 018 = 3d882000", "w 024 = 08038220",
	        "i 05 = 11"};

	reset();
	CHECK_INT(w2182_seq_stage(&io, HAL_W2182_STAGE_PORT), 0);
	expect_writes(port, 7);
	reset();
	CHECK_INT(w2182_seq_stage(&io, HAL_W2182_STAGE_SETUP), 0);
	expect_writes(setup, 17);
	reset();
	CHECK_INT(w2182_seq_stage(&io, HAL_W2182_STAGE_7C0), 0);
	expect_writes(r7c0, 2);
	reset();
	CHECK_INT(w2182_seq_stage(&io, HAL_W2182_STAGE_CLK28), 0);
	CHECK_INT(w2182_seq_stage(&io, HAL_W2182_STAGE_CLK18), 0);
	CHECK_INT(w2182_seq_stage(&io, HAL_W2182_STAGE_CLK24), 0);
	CHECK_INT(w2182_seq_stage(&io, HAL_W2182_STAGE_IDX5), 0);
	expect_writes(clk, 4);
	CHECK_INT(w2182_seq_stage(&io, 0), -EINVAL);
	reset();
	bus_regs[0x830 / 4] = 0x00010000;
	CHECK_INT(w2182_seq_stage(&io, HAL_W2182_STAGE_C002), 0);
	CHECK_INT(w2182_seq_stage(&io, HAL_W2182_STAGE_830), 0);
	static const char *const audio[] = {"w 810 = 00004000", "w 830 = 00010001"};
	expect_writes(audio, 2);
	/* Fact 66: property 4, read-modify-writes on example values (the phone's aren't known). */
	reset();
	bus_regs[0x1DB0 / 4] = 0x00444001;
	bus_regs[0x1DB4 / 4] = 0x00440010;
	bus_regs[0x1DA4 / 4] = 0x07800183;
	bus_regs[0x1DA8 / 4] = 0x07000183;
	CHECK_INT(w2182_seq_stage(&io, HAL_W2182_STAGE_ROUTE), 0);
	static const char *const route[] = {"w 1d88 = 00000010", "w 1d8c = 00000001",
	        "w 1d90 = 00000021", "w 1d84 = 800000f3", "w 1db0 = 00000001", "w 1db4 = 00000010",
	        "w 1da4 = 00800183", "w 1da8 = 00000183"};
	expect_writes(route, 8);
	CHECK_INT(w2182_seq_stage(&io, 11), -EINVAL);
	reset();
	CHECK_INT(w2182_seq_power_up(&io, NULL), 0); /* back to polled reads after the 0x018 write */
	never_ready = true;
	CHECK_INT(w2182_seq_stage(&io, HAL_W2182_STAGE_7C0), -ETIMEDOUT);
}

/* Fact 49: after 0x018 the ready bit stays low but the chip answers; the stock reads unpolled. */
static void test_read_after_018(void) {
	uint32_t v = 0;

	reset();
	CHECK_INT(w2182_seq_power_up(&io, NULL), 0);
	bus_regs[0x41C / 4] = 0x02080000;
	never_ready = true;
	CHECK_INT(w2182_seq_read(&io, 0x41C, &v), -ETIMEDOUT);
	never_ready = false;
	CHECK_INT(w2182_seq_stage(&io, HAL_W2182_STAGE_CLK18), 0);
	never_ready = true;
	CHECK_INT(w2182_seq_read(&io, 0x41C, &v), 0);
	CHECK_INT((int)v, 0x02080000);
	never_ready = false;
	CHECK_INT(w2182_seq_power_up(&io, NULL), 0);
	never_ready = true;
	CHECK_INT(w2182_seq_read(&io, 0x41C, &v), -ETIMEDOUT);
}

/* Fact 40: the stock's switch into the panel session and back (v40 A02AEF98, A043530C, A02AEDC0).
 */
static void test_bypass(void) {
	static const char *const on[] = {"pin 78 = c100", "pin 79 = c100", "pin 80 = c100",
	        "pin 81 = c100", "pin 82 = c100", "pin 83 = c100", "pin 84 = c100", "pin 85 = c100",
	        "pin 24 = a100", "pin 30 = c100", "pin 23 = c100", "pin 91 = c100", "pin 92 = c100",
	        "pin 93 = c100", "pin 94 = c100", "pin 95 = c100", "pin 87 high", "clk32 off",
	        "pin 25 = 0211", "pin 26 = 0211", "pin 96 = 0210", "pin 97 = 0211", "pin 98 = 0211",
	        "pin 24 = 2211", "pin 30 = 4011", "pin 23 = 4011", "pin 91 = 4011", "pin 92 = 4011",
	        "pin 93 = 4011", "pin 94 = 4011", "pin 95 = 4011"};
	static const char *const off[] = {"pin 90 = 0002", "pin 63 = 0003", "pin 25 = 0030",
	        "pin 26 = 0030", "pin 96 = 0030", "pin 97 = 0030", "pin 98 = 0030", "pin 86 = a003",
	        "clk32 on", "pin 87 low", "wait 19 ms", "pin 78 = 0033", "pin 79 = 0033",
	        "pin 80 = 0033", "pin 81 = 0033", "pin 82 = 0033", "pin 83 = 0033", "pin 84 = 0033",
	        "pin 85 = 0033", "pin 24 = 0033", "pin 30 = 0033", "pin 23 = 0033", "pin 91 = 0033",
	        "pin 92 = 0033", "pin 93 = 0033", "pin 94 = 0033", "pin 95 = 0033"};
	const int n_on = (int)(sizeof(on) / sizeof(on[0])), n_off = (int)(sizeof(off) / sizeof(off[0]));

	reset();
	w2182_seq_bypass(&io, true);
	expect(on, n_on, 0);
	CHECK_INT(n_events, n_on);
	reset();
	w2182_seq_bypass(&io, false);
	expect(off, n_off, 0);
	CHECK_INT(n_events, n_off);
}

static void test_allow_list(void) {
	CHECK(w2182_write_allowed(0x41C, 0x02080000));
	CHECK(w2182_write_allowed(0x838, 0x003C0000));
	CHECK(w2182_write_allowed(0x41C, 0x02080008));  /* GPIO3 steady light */
	CHECK(!w2182_write_allowed(0x420, 0x00060002)); /* GPIO17 flash trigger */
	CHECK(!w2182_write_allowed(0x41C, 0x02080009));
	CHECK(!w2182_write_allowed(0x85C, 0x20000000)); /* flash routed to GPIO3 */
}

static void test_frames(void) {
	CHECK_INT(W2182_FRAMES_MS(3), 14);
	CHECK_INT(W2182_FRAMES_MS(4), 19);
}

/* A chip the stock left set up, with the ready bit gone (fact 49): read, never written. */
static void test_snapshot(void) {
	static uint32_t values[W2182_DUMP_REGS];
	uint32_t id = 0;

	reset();
	never_ready = true;
	needs_44_bits = true;
	mmicif[W2182_MMICIF_44 / 4] = 0x18u; /* as the stock left it; mmicif_setup() clears bit 4 */
	for (size_t i = 0; i < W2182_DUMP_REGS; i++)
		bus_regs[w2182_dump_regs[i] / 4] = 0xA5000000u + w2182_dump_regs[i];
	CHECK_INT(w2182_seq_snapshot(&io, &id, values), 0);
	CHECK_INT((long)id, (long)HAL_W2182_CHIP_ID);
	CHECK_INT(n_writes, 0);
	for (int i = 0; i < n_events; i++)
		CHECK(strncmp(events[i], "mmicif", 6) != 0);
	for (size_t i = 1; i < W2182_DUMP_REGS; i++) {
		if (w2182_dump_regs[i] != 0x490) /* the fake's strap input */
			CHECK_INT((long)values[i], (long)(0xA5000000u + w2182_dump_regs[i]));
	}
	for (int i = 0; i < n_events; i++) {
		CHECK(strcmp(events[i], "pin 89 low") != 0);
		CHECK(strcmp(events[i], "pin 112 low") != 0);
		CHECK(strcmp(events[i], "pin 87 high") != 0);
	}
	CHECK_INT(w2182_dump_regs[0], 0);
	for (size_t i = 1; i < W2182_DUMP_REGS; i++)
		CHECK(w2182_dump_regs[i] > w2182_dump_regs[i - 1] && w2182_dump_regs[i] < 0x2400);

	/* The stock hadn't set the MMICIF up for register reads: nothing is touched. */
	reset();
	needs_44_bits = true;
	CHECK_INT(w2182_seq_snapshot(&io, &id, values), -EAGAIN);
	CHECK_INT(n_writes, 0);
	CHECK_INT(n_events, 0);

	needs_44_bits = false;
	reset();
	mmicif[W2182_MMICIF_44 / 4] = 0x18u;
	chip_id = 0xFFFFFFFFu;
	CHECK_INT(w2182_seq_snapshot(&io, &id, values), -ENODEV);
	CHECK_INT(n_writes, 0);
}

int main(void) {
	test_frames();
	test_power_up();
	test_wrong_id();
	test_timeout();
	test_held_off();
	test_gpio_safe();
	test_power_down();
	test_hold_flash_off();
	test_panel_detect();
	test_panel_reset_release();
	test_stages();
	test_read_after_018();
	test_bypass();
	test_allow_list();
	test_snapshot();
	return check_result("test_w2182");
}
