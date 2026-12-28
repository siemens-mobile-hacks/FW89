/* SPDX-License-Identifier: MIT */
/*
 * W2182 host-bus diagnosis for the owner's S75 (RAM boot, doc/hw/w2182.md "Hardware steps"):
 * the chip never set status bit 7 after FW89's id read (hardware, 2026-12-10). Each attempt
 * powers the chip up with one candidate change, reads the chip id (register 0), prints the
 * SGOLD2-side state and powers the chip down again (fact 10). The candidates come from the stock
 * firmware (facts 26-33), cheapest first; the last ones turn on the chip's only clock, CLK32
 * (fact 26), which FW89 never did.
 *
 * Writes only: SGOLD2 pins of the W2182 path, the MMICIF, the MMICIF's W2182 window (the id
 * command only), CGU_CON2's CLK32K_EN and GPIO 61 (both restored after each attempt) and, if the
 * RTC's 32 kHz oscillator is off, the stock's RTC start (doc/hw/rtc.md facts 2-3). No PMIC
 * write, no backlight or boost, no W2182 register write: the flash LED has no supply
 * (doc/hw/board-s75.md fact 45). In the emulator, which has no W2182, every attempt times out.
 */
#include <errno.h>
#include <stdint.h>

#include <board.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/rtc.h>
#include <hal/w2182.h>
#include <hal/wdt.h>
#include <pmb887x.h>

#include "../tap.h"

#if FW89_IMAGE_HAS_W2182
#define PIN_CLK32 61
#define PIN_WAIT  86
#define PIN_CD    25

#define CFG_OUT_LOW  0x0500u
#define CFG_OUT_HIGH 0x0700u
#define CFG_CLK32    HAL_GPIO_OUT_ALT(1) /* bsp pmb8876.cfg: DSPIN0 ALT1_OS = CGU:CLK32 */

#define BUS_DATA       0x00000u
#define BUS_STATUS_FW  0xF0000u
#define BUS_STATUS_ATI 0x20000u
#define BUS_READY      0x80u

enum {
	CLK32 = 1u << 0,     /* GPIO 61 = CLK32 output and CGU_CON2.CLK32K_EN, as the stock */
	CTRL_IDLE = 1u << 1, /* bus control pins idle (CS, WR, RD high) while the reset is released */
	LONG = 1u << 2,     /* 100 ms reset, 300 ms after it, 50 ms before the data pins, 500 ms poll */
	WAIT_INT = 1u << 3, /* MM_INT0/1 as inputs from the start, levels watched after the reset */
	ATI = 1u << 4,      /* status halfword at 0xFA020000 instead of 0xFA0F0000 */
	BUS16 = 1u << 5,    /* the command as two halfwords, the id as two halfword reads */
	MMICIF18 = 1u << 6, /* MMICIF +0x44 |= 0x18 (the stock's value after the id) before the read */
	ALL_READS = 1u << 7, /* every read variant in turn */
};

struct attempt {
	const char *name;
	unsigned int flags;
};

static const struct attempt attempts[] = {
        {"A baseline (FW89 before CLK32)", 0},
        {"B long waits", LONG},
        {"C MM_INT watched", LONG | WAIT_INT},
        {"D status at 0xFA020000", ATI},
        {"E 16-bit accesses", BUS16},
        {"F MMICIF +0x44 |= 0x18 first", MMICIF18},
        {"G control pins idle at reset", CTRL_IDLE},
        {"H CLK32 on (stock)", CLK32},
        {"I CLK32, long waits, MM_INT watched", CLK32 | LONG | WAIT_INT},
        {"J CLK32, idle pins, long waits, every read",
                CLK32 | CTRL_IDLE | LONG | WAIT_INT | ALL_READS},
};

static const uint8_t ctrl_pins[] = {25, 26, 96, 97, 98};
static const uint8_t data_pins[] = {78, 79, 80, 81, 82, 83, 84, 85, 24, 30, 23, 91, 92, 93, 94, 95};
static const uint8_t state_pins[] = {61, 63, 90, 86, 87, 89, 112, 113, 25, 26, 96, 97, 98, 78, 24};

/* The pins' configuration when the suite started (the boot ROM's), restored before each attempt. */
static uint32_t boot_ctrl[sizeof(ctrl_pins)], boot_data[sizeof(data_pins)], boot_wait, boot_clk32;
static uint32_t boot_con2;

static void wait_us(uint32_t us) {
	const uint64_t end = hal_time_us() + us;
	while (hal_time_us() < end)
		hal_pmic_wdt_poll();
}

static void wait_ms(uint32_t ms) {
	wait_us(ms * 1000u);
}

static void bus_w16(uint32_t off, uint16_t v) {
	*(volatile uint16_t *)(MMICIF_MMAP_BASE + off) = v;
}

static uint16_t bus_r16(uint32_t off) {
	return *(volatile uint16_t *)(MMICIF_MMAP_BASE + off);
}

static void bus_w32(uint32_t off, uint32_t v) {
	MMIO32(MMICIF_MMAP_BASE + off) = v;
}

static uint32_t bus_r32(uint32_t off) {
	return MMIO32(MMICIF_MMAP_BASE + off);
}

static uint32_t mmicif(uint32_t off) {
	return MMIO32(MMICIF_BASE + off);
}

static uint32_t rtc_ctrl(void) {
	SCU_RTCIF = 0xAA;
	const uint32_t ctrl = RTC_CTRL;
	SCU_RTCIF = 0;
	return ctrl;
}

static unsigned int levels(void) {
	return (hal_gpio_read(90) ? 1u : 0u) | (hal_gpio_read(63) ? 2u : 0u);
}

static void print_state(const char *tag) {
	uint32_t p[sizeof(state_pins)];

	for (unsigned int i = 0; i < sizeof(state_pins); i++)
		p[i] = GPIO_PIN(state_pins[i]);
	tap_diag("%s pins 61=%04x 63=%04x 90=%04x 86=%04x 87=%04x 89=%04x 112=%04x 113=%04x", tag,
	        (unsigned)p[0], (unsigned)p[1], (unsigned)p[2], (unsigned)p[3], (unsigned)p[4],
	        (unsigned)p[5], (unsigned)p[6], (unsigned)p[7]);
	tap_diag("%s pins 25=%04x 26=%04x 96=%04x 97=%04x 98=%04x 78=%04x 24=%04x", tag, (unsigned)p[8],
	        (unsigned)p[9], (unsigned)p[10], (unsigned)p[11], (unsigned)p[12], (unsigned)p[13],
	        (unsigned)p[14]);
	tap_diag("%s MMICIF CLC %08x CONFIG %08x 2C %08x 44 %08x 48 %08x 4C %08x 50 %08x 54 %08x", tag,
	        (unsigned)mmicif(0x00), (unsigned)mmicif(0x08), (unsigned)mmicif(0x2C),
	        (unsigned)mmicif(0x44), (unsigned)mmicif(0x48), (unsigned)mmicif(0x4C),
	        (unsigned)mmicif(0x50), (unsigned)mmicif(0x54));
	tap_diag("%s MMICIF 70 %08x 74 %08x 78 %08x 80 %08x; CGU CON1 %08x CON2 %08x CON3 %08x; RTC "
	         "CTRL %08x",
	        tag, (unsigned)mmicif(0x70), (unsigned)mmicif(0x74), (unsigned)mmicif(0x78),
	        (unsigned)mmicif(0x80), (unsigned)CGU_CON1, (unsigned)CGU_CON2, (unsigned)CGU_CON3,
	        (unsigned)rtc_ctrl());
}

/* The stock's 32 kHz oscillator start, only if it is off (doc/hw/rtc.md facts 2-3). */
static void rtc_clock_on(void) {
	const uint32_t ctrl = rtc_ctrl();
	if ((ctrl & (RTC_CTRL_PU32K | RTC_CTRL_CLK32KEN)) == (RTC_CTRL_PU32K | RTC_CTRL_CLK32KEN) &&
	        !(ctrl & RTC_CTRL_RTCBAD))
		return;
	tap_diag("RTC CTRL %08x: starting the 32 kHz oscillator (700 ms)", (unsigned)ctrl);
	if (hal_rtc_start())
		wait_ms(700);
	hal_rtc_clock_enable();
}

static void clk32(bool on) {
	if (on) {
		hal_gpio_config(PIN_CLK32, CFG_CLK32);
		CGU_CON2 |= CGU_CON2_CLK32K_EN;
	} else {
		CGU_CON2 = (CGU_CON2 & ~CGU_CON2_CLK32K_EN) | (boot_con2 & CGU_CON2_CLK32K_EN);
		hal_gpio_config(PIN_CLK32, boot_clk32);
	}
}

/* doc/hw/w2182.md fact 4. */
static void mmicif_setup(void) {
	MMIO32(MMICIF_BASE + 0x00) = (mmicif(0x00) & 0xFF0000C2u) | 0x10100u;
	MMIO32(MMICIF_BASE + 0x08) = (mmicif(0x08) & ~3u) | 1u;
	MMIO32(MMICIF_BASE + 0x2C) = 0x02000000u;
	MMIO32(MMICIF_BASE + 0x44) = (mmicif(0x44) & ~0x3D0u) | 0x40u;
	MMIO32(MMICIF_BASE + 0x48) = 0x0400090Au;
	MMIO32(MMICIF_BASE + 0x4C) = 0;
	MMIO32(MMICIF_BASE + 0x50) = 0x1F1F1F00u;
	MMIO32(MMICIF_BASE + 0x54) = 0x09000200u;
	MMIO32(MMICIF_BASE + 0x78) = 0xFFu;
	MMIO32(MMICIF_BASE + 0x70) = 0xFFu;
	MMIO32(MMICIF_BASE + 0x80) = 0;
	MMIO32(MMICIF_BASE + 0x44) = (mmicif(0x44) & ~0x3C0u) | 0x140u;
}

static void watch_int(const char *tag, uint32_t ms) {
	const uint64_t start = hal_time_us();
	unsigned int last = levels();

	tap_diag("%s MM_INT0/1 levels %u/%u", tag, last & 1u, last >> 1);
	while (hal_time_us() - start < ms * 1000ull) {
		hal_pmic_wdt_poll();
		const unsigned int now = levels();
		if (now != last) {
			tap_diag("%s MM_INT0/1 -> %u/%u at %lu us", tag, now & 1u, now >> 1,
			        (unsigned long)(hal_time_us() - start));
			last = now;
		}
	}
}

/* Fact 5 and fact 6, with the attempt's changes. */
static void power_up(const char *tag, unsigned int f) {
	for (unsigned int i = 0; i < sizeof(ctrl_pins); i++)
		hal_gpio_config(ctrl_pins[i], boot_ctrl[i]);
	for (unsigned int i = 0; i < sizeof(data_pins); i++)
		hal_gpio_config(data_pins[i], boot_data[i]);
	hal_gpio_config(PIN_WAIT, boot_wait);
	if (f & CTRL_IDLE) {
		/* The stock's early state (v40 A01CBADC): CD low, CS1, CS2, WR, RD high. */
		for (unsigned int i = 0; i < sizeof(ctrl_pins); i++)
			hal_gpio_config(ctrl_pins[i], ctrl_pins[i] == PIN_CD ? CFG_OUT_LOW : CFG_OUT_HIGH);
	}
	if (f & WAIT_INT) {
		hal_gpio_config(90, 0x0002);
		hal_gpio_config(63, 0x0003);
	}
	hal_gpio_config(89, CFG_OUT_LOW);
	hal_gpio_config(112, CFG_OUT_LOW);
	hal_gpio_config(87, CFG_OUT_LOW);
	hal_gpio_config(113, CFG_OUT_LOW);
	if (f & CLK32)
		clk32(true);
	mmicif_setup();
	hal_gpio_write(89, false);
	hal_gpio_write(112, true);
	hal_gpio_write(87, false);
	wait_ms(f & LONG ? 100 : 19);
	hal_gpio_write(89, true);
	tap_diag("%s at the reset release: 25=%04x 26=%04x 96=%04x 97=%04x 98=%04x 86=%04x 61=%04x",
	        tag, (unsigned)GPIO_PIN(25), (unsigned)GPIO_PIN(26), (unsigned)GPIO_PIN(96),
	        (unsigned)GPIO_PIN(97), (unsigned)GPIO_PIN(98), (unsigned)GPIO_PIN(PIN_WAIT),
	        (unsigned)GPIO_PIN(PIN_CLK32));
	if (f & WAIT_INT)
		watch_int(tag, f & LONG ? 300 : 19);
	else
		wait_ms(f & LONG ? 300 : 19);

	hal_gpio_config(90, 0x0002);
	hal_gpio_config(63, 0x0003);
	for (unsigned int i = 0; i < sizeof(ctrl_pins); i++)
		hal_gpio_config(ctrl_pins[i], 0x0030);
	hal_gpio_config(PIN_WAIT, 0xA003);
	hal_gpio_write(87, false);
	wait_ms(f & LONG ? 50 : 19);
	for (unsigned int i = 0; i < sizeof(data_pins); i++)
		hal_gpio_config(data_pins[i], 0x0033);
	if (f & MMICIF18)
		MMIO32(MMICIF_BASE + 0x44) |= 0x18u;
}

/* The status poll; returns the time to the ready bit in us, or -ETIMEDOUT. */
static int32_t poll_ready(uint32_t status, uint32_t timeout_us, uint16_t *first, uint16_t *last) {
	const uint64_t start = hal_time_us();
	*first = bus_r16(status);
	*last = *first;
	while (!(*last & BUS_READY)) {
		const uint64_t t = hal_time_us() - start;
		if (t > timeout_us)
			return -ETIMEDOUT;
		hal_pmic_wdt_poll();
		*last = bus_r16(status);
	}
	return (int32_t)(hal_time_us() - start);
}

/* Fact 7's read of register reg, 32-bit or as halfwords; returns the poll's result. */
static int32_t read_reg(const char *tag, const char *how, uint32_t status, bool bus16, uint32_t reg,
        uint32_t timeout_us, uint32_t *value) {
	uint16_t first, last;

	bus_w16(status, 0);
	if (bus16) {
		bus_w16(BUS_DATA, (uint16_t)reg);
		bus_w16(BUS_DATA + 2, 1);
	} else {
		bus_w32(BUS_DATA, 0x10000u + reg);
	}
	const int32_t ret = poll_ready(status, timeout_us, &first, &last);
	*value = bus16 ? (uint32_t)bus_r16(BUS_DATA) | (uint32_t)bus_r16(BUS_DATA + 2) << 16
	               : bus_r32(BUS_DATA);
	tap_diag("%s %s reg 0x%03x: %s %ld us, status %04x -> %04x, data 0x%08x, MMICIF 74 %08x", tag,
	        how, (unsigned)reg, ret < 0 ? "TIMEOUT after" : "ready in",
	        (long)(ret < 0 ? (int32_t)timeout_us : ret), first, last, (unsigned)*value,
	        (unsigned)mmicif(0x74));
	return ret;
}

/* 2: the W2182's id, 1: the ready bit with another value (a floating bus reads 0xFFFF), 0: none. */
static int read_id(const char *tag, unsigned int f) {
	const uint32_t timeout = f & LONG ? 500000u : 10000u;
	struct {
		const char *how;
		uint32_t status;
		bool bus16;
		bool on;
	} reads[] = {
	        {"32-bit, status 0xFA0F0000", BUS_STATUS_FW, false, !(f & (ATI | BUS16))},
	        {"32-bit, status 0xFA020000", BUS_STATUS_ATI, false, (f & ATI) && !(f & BUS16)},
	        {"16-bit, status 0xFA0F0000", BUS_STATUS_FW, true, (f & BUS16) != 0},
	};
	int answered = 0;

	for (unsigned int i = 0; i < sizeof(reads) / sizeof(reads[0]); i++) {
		if (!reads[i].on && !(f & ALL_READS))
			continue;
		uint32_t id = 0;
		const int32_t ret =
		        read_reg(tag, reads[i].how, reads[i].status, reads[i].bus16, 0, timeout, &id);
		if (ret >= 0 && id == HAL_W2182_CHIP_ID) {
			tap_diag("%s ANSWERED: id 0x%08x, the W2182's", tag, (unsigned)id);
			uint32_t v;
			read_reg(tag, reads[i].how, reads[i].status, reads[i].bus16, 0x004, timeout, &v);
			answered = 2;
		} else if (ret >= 0) {
			tap_diag("%s ready bit, but id 0x%08x is not the W2182's", tag, (unsigned)id);
			if (!answered)
				answered = 1;
		}
	}
	tap_diag("%s raw: 0xFA0F0000 %04x, 0xFA020000 %04x", tag, bus_r16(BUS_STATUS_FW),
	        bus_r16(BUS_STATUS_ATI));
	return answered;
}

static void attempt(const struct attempt *a, char letter, char *summary) {
	char tag[4] = {letter, ':', 0, 0};

	tap_diag("%s --- %s ---", tag, a->name);
	power_up(tag, a->flags);
	print_state(tag);
	const int answered = read_id(tag, a->flags);
	hal_w2182_power_down();
	MMIO32(MMICIF_BASE + 0x44) &= ~0x18u;
	if (a->flags & CLK32)
		clk32(false);
	*summary = answered == 2 ? letter : answered == 1 ? (char)(letter - 'A' + 'a') : '.';
	tap_ok(GPIO_PIN(112) == CFG_OUT_LOW && GPIO_PIN(89) == CFG_OUT_LOW &&
	                (CGU_CON2 & CGU_CON2_CLK32K_EN) == (boot_con2 & CGU_CON2_CLK32K_EN) &&
	                GPIO_PIN(PIN_CLK32) == boot_clk32,
	        "%s: done, powered down, CLK32 as found", a->name);
	/* Fact 10 leaves the reset low with MM_EN off: give the core supply time to fall. */
	wait_ms(200);
}
#endif

HALTEST_SUITE(w2182_diag) {
#if !FW89_IMAGE_HAS_W2182
	tap_skip("W2182 diagnosis", "the S75 only");
#else
	char summary[sizeof(attempts) / sizeof(attempts[0]) + 1] = {0};
	uint8_t v;

	for (unsigned int i = 0; i < sizeof(ctrl_pins); i++)
		boot_ctrl[i] = GPIO_PIN(ctrl_pins[i]);
	for (unsigned int i = 0; i < sizeof(data_pins); i++)
		boot_data[i] = GPIO_PIN(data_pins[i]);
	boot_wait = GPIO_PIN(PIN_WAIT);
	boot_clk32 = GPIO_PIN(PIN_CLK32);
	boot_con2 = CGU_CON2;

	print_state("start:");
	const int pmic = hal_pmic_init();
	tap_diag("start: PMIC init %d, id 0x%02x", pmic, hal_pmic_id());
	for (uint8_t reg = 0x06; reg <= 0x0B && pmic == 0; reg++) {
		const int ret = hal_pmic_read(reg, &v);
		tap_diag("start: PMIC 0x%02x = 0x%02x (%d)", reg, v, ret);
	}
	rtc_clock_on();
	tap_diag("start: RTC CTRL %08x", (unsigned)rtc_ctrl());

	for (unsigned int i = 0; i < sizeof(attempts) / sizeof(attempts[0]); i++)
		attempt(&attempts[i], (char)('A' + i), &summary[i]);

	tap_diag("summary (capital: the W2182's id, small: ready bit with another value, .: timeout): "
	         "%s",
	        summary);
	tap_ok(GPIO_PIN(112) == CFG_OUT_LOW, "end: MM_EN low");
#endif
}
