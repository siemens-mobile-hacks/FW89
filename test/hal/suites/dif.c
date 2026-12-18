/* SPDX-License-Identifier: MIT */
/*
 * hal/dif: set-up, command and data bytes, the panel's id read, and DMA pixel transfers of
 * several packets with an odd last pixel, against the board's panel (doc/hw/display.md). On the
 * EL71 the pixels are read back from the JBT6K71's GRAM; the emulator's SSD1286 can't be read
 * (doc/emu-gaps/2026-12-06-ssd1286-no-id-read.md), so on the S75 only the transfer itself is
 * checked.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/dif.h>
#include <hal/os.h>
#include <hal/wdt.h>
#include <pmb887x.h>

#include "../tap.h"

#define JBT (fw89_board()->panel == FW89_PANEL_JBT6K71)
#define L2F (fw89_board()->panel == FW89_PANEL_L2F50333T)
#define W   FW89_BOARD_PANEL_WIDTH
#define H   FW89_BOARD_PANEL_HEIGHT
/* Two full packets of the larger board (0xFFF words), then an odd remainder. */
#define MAX_PX (2 * 0xFFF * 2 + 1001)

static uint16_t px[MAX_PX] __attribute__((aligned(HAL_DCACHE_LINE)));
static volatile unsigned int done_calls;
static volatile int done_status;

static void on_done(int status, void *arg) {
	(void)arg;
	done_status = status;
	done_calls++;
}

static uint16_t sample(size_t i) {
	return (uint16_t)(i * 0x9E37u + 0x1234u);
}

static int cmd(uint16_t reg) {
	if (JBT) {
		const uint8_t b[2] = {(uint8_t)(reg >> 8), (uint8_t)reg};
		return hal_dif_write_cmd(b, 2);
	}
	const uint8_t b = (uint8_t)reg;
	return hal_dif_write_cmd(&b, 1);
}

static int reg_write(uint16_t reg, uint16_t value) {
	const uint8_t b[2] = {(uint8_t)(value >> 8), (uint8_t)value};
	int ret = cmd(reg);
	return ret < 0 ? ret : hal_dif_write_data(b, 2);
}

/* Full-screen window, address counter at (x, y), then the GRAM command. */
static int gram_at(unsigned int x, unsigned int y) {
	int ret = 0;

	if (JBT) {
		static const uint16_t regs[][2] = {{0x406, 0}, {0x407, W - 1}, {0x408, 0}, {0x409, H - 1}};
		for (unsigned int i = 0; i < 4 && ret == 0; i++)
			ret = reg_write(regs[i][0], regs[i][1]);
		if (ret == 0)
			ret = reg_write(0x200, (uint16_t)x);
		if (ret == 0)
			ret = reg_write(0x201, (uint16_t)y);
		return ret < 0 ? ret : cmd(0x202);
	}
	ret = reg_write(0x44, (uint16_t)(((W - 1) & 0xFF) << 8));
	if (ret == 0)
		ret = reg_write(0x45, (uint16_t)(((H - 1) & 0xFF) << 8));
	if (ret == 0)
		ret = reg_write(0x21, (uint16_t)(y << 8 | x));
	return ret < 0 ? ret : cmd(0x22);
}

static void test_init(void) {
	tap_eq_u32("hal_dif_init", 0, (uint32_t)hal_dif_init());
	tap_eq_u32("DIF parallel mode", DIF_PERREG_DIFPERMODE_PARALLEL,
	        DIF_PERREG & DIF_PERREG_DIFPERMODE);
	tap_eq_u32("CSREG: CS1, 1x8", DIF_CSREG_CS1 | DIF_CSREG_BSCONF_1x8BIT, DIF_CSREG);
	tap_eq_u32("LCDTIM1 (stock frame value)",
	        JBT ? 0x00000400u : L2F ? 0x00010600u : 0x00001000u, DIF_LCDTIM1);
	tap_eq_u32("LCDTIM2 (stock frame value)",
	        JBT ? 0x02000400u : L2F ? 0x05010602u : 0x08010900u, DIF_LCDTIM2);
	tap_ok((DMAC_CONFIG & DMAC_CONFIG_ENABLE) != 0, "DMAC enabled");
	tap_eq_u32("words per packet", JBT ? 0xFF0u : 0xFFFu, (uint32_t)hal_dif_packet_words());
	tap_ok(hal_dif_init() == 0, "hal_dif_init again");
	tap_eq_u32("IMSC: the TX requests (as the bsp)", 0xF0u, DIF_IMSC);
}

/* S75, EL71, E71: the strap read leaves its pins as hal_dif_init set them. */
static void test_strap(void) {
	const unsigned int pins[4] = {GPIO_DIF_CS1, GPIO_DIF_CD, GPIO_DIF_D0, GPIO_DIF_D1};
	uint32_t before[4];

	if (L2F) {
		tap_eq_u32("panel strap: not on this board", (uint32_t)-ENOTSUP,
		        (uint32_t)hal_dif_panel_strap());
		return;
	}
	for (int i = 0; i < 4; i++)
		before[i] = GPIO_PIN(pins[i]) & ~GPIO_DATA;
	int bits = hal_dif_panel_strap();
	tap_ok(bits >= 0 && bits <= (JBT ? 63 : 7), "panel strap read: %d", bits);
	tap_diag("strap 0x%02x (the emulator reads all low: doc/emu-gaps/%s)", (unsigned int)bits,
	        JBT ? "2026-12-14-el71-panel-strap.md" : "2026-12-06-s75-panel-strap.md");
	for (int i = 0; i < 4; i++)
		tap_eq_u32("pin back on the DIF", before[i], GPIO_PIN(pins[i]) & ~GPIO_DATA);
}

/* EL71, E71: the stock's VD loopback leaves DIF_VD and GPIO 108 exactly as they were. */
static void test_vd_loopback(void) {
	if (!JBT) {
		tap_eq_u32("VD loopback: not on this board", (uint32_t)-ENOTSUP,
		        (uint32_t)hal_dif_vd_loopback());
		return;
	}
	uint32_t vd = GPIO_PIN(GPIO_DIF_VD), rx = GPIO_PIN(GPIO_USIF_RXD_MRST);
	int bits = hal_dif_vd_loopback();

	tap_ok(bits >= 0 && bits <= 3, "VD loopback read: %d", bits);
	tap_diag("VD loopback high %d low %d (the emulator reads 0 0)", bits & 1, bits >> 1 & 1);
	tap_eq_u32("DIF_VD restored", vd & ~GPIO_DATA, GPIO_PIN(GPIO_DIF_VD) & ~GPIO_DATA);
	tap_eq_u32("GPIO 108 restored", rx & ~GPIO_DATA, GPIO_PIN(GPIO_USIF_RXD_MRST) & ~GPIO_DATA);
}

static void test_bytes_and_id(void) {
	uint8_t id[8] = {0};

	hal_dif_panel_reset(true);
	hal_msleep(10);
	hal_dif_panel_reset(false);
	hal_msleep(JBT ? 110 : 10);
	tap_eq_u32("sync", 0, (uint32_t)(JBT ? hal_dif_sync() : 0));
	tap_eq_u32("command bytes", 0, (uint32_t)cmd(0));
	tap_ok((DIF_STAT & DIF_STAT_BSY) == 0 && DIF_TXFFS_STAT == 0, "bus idle after the bytes");
	if (!JBT) {
		tap_skip("panel device code", "the emulator's SSD1286 and L2F50333T have no read");
		return;
	}
	tap_eq_u32("id read", 0, (uint32_t)hal_dif_read_data(id, sizeof(id)));
	tap_eq_u32("JBT6K71 device code", 0x71147114u,
	        (uint32_t)id[0] << 24 | (uint32_t)id[1] << 16 | (uint32_t)id[6] << 8 | id[7]);
	tap_eq_u32("LCDTIM1 back to the write timing", 0x00000400u, DIF_LCDTIM1);
}

/* Reads n pixels from GRAM (x, y) on (JBT6K71: one dummy pixel first). */
static bool read_back(unsigned int x, unsigned int y, uint16_t *out, unsigned int n) {
	uint8_t raw[2 + 2 * 8];

	if (n > 8 || gram_at(x, y) < 0 || hal_dif_read_data(raw, 2 + 2 * n) < 0)
		return false;
	for (unsigned int i = 0; i < n; i++)
		out[i] = (uint16_t)(raw[2 + 2 * i] << 8 | raw[3 + 2 * i]);
	return true;
}

static void check_gram(const char *what, size_t first, size_t n) {
	uint16_t got[4];
	bool ok = true;
	const size_t at[] = {0, 1, n / 2, n - 4};

	for (unsigned int k = 0; k < 4 && ok; k++) {
		size_t i = first + at[k];
		ok = read_back((unsigned int)(i % W), (unsigned int)(i / W), got, 4);
		for (unsigned int j = 0; j < 4 && ok; j++) {
			if (got[j] != sample(i + j)) {
				tap_diag("pixel %u: 0x%04x, expected 0x%04x", (unsigned)(i + j), got[j],
				        sample(i + j));
				ok = false;
			}
		}
	}
	tap_ok(ok, "%s: GRAM holds the pixels, high byte first", what);
}

static void test_dma(size_t n, const char *what) {
	for (size_t i = 0; i < n; i++)
		px[i] = sample(i);
	done_calls = 0;
	done_status = 1;
	tap_eq_u32("window", 0, (uint32_t)gram_at(0, 0));

	/* Busy and a second transfer are tried right after the start, before any TAP line takes its
	 * time on the serial port. A transfer that had already ended when they looked (an emulator
	 * its host held up) is tried again. */
	bool dma = n > 2 * hal_dif_packet_words(), busy = false;
	int ret, second = 0;
	uint64_t t0;

	for (int attempt = 0;; attempt++) {
		t0 = hal_time_us();
		ret = hal_dif_write_pixels_async(px, n, on_done, NULL);
		if (ret || !dma)
			break;
		busy = hal_dif_busy();
		second = busy ? hal_dif_write_pixels_async(px, 2, on_done, NULL) : 0;
		if (busy || done_calls == 0 || attempt == 4)
			break;
		done_calls = 0;
		done_status = 1;
		gram_at(0, 0);
	}
	tap_eq_u32(what, 0, (uint32_t)ret);
	if (dma) {
		tap_ok(busy, "%s: busy while the DMA runs", what);
		tap_eq_u32("second transfer while busy", (uint32_t)-EBUSY, (uint32_t)second);
	}
	while (done_calls == 0 && hal_time_us() - t0 < 1000000u)
		hal_pmic_wdt_poll();
	uint32_t us = (uint32_t)(hal_time_us() - t0);
	tap_eq_u32("done called once", 1, done_calls);
	tap_eq_u32("done status", 0, (uint32_t)done_status);
	tap_ok(!hal_dif_busy(), "%s: not busy afterwards", what);
	tap_ok((DMAC_CH_CONFIG(1) & DMAC_CH_CONFIG_ENABLE) == 0, "DMA channel 1 off");
	tap_ok((DIF_ERRIRQSS & DIF_ERRIRQSS_TXFOFL) == 0, "no TX FIFO overflow");
	tap_eq_u32("CSREG back to CS1, 1x8", DIF_CSREG_CS1 | DIF_CSREG_BSCONF_1x8BIT, DIF_CSREG);
	tap_diag("%u pixels in %u us", (unsigned)n, (unsigned)us);
	if (JBT)
		check_gram(what, 0, n);
	else
		tap_skip("GRAM read-back", "the emulator's SSD1286 and L2F50333T have no read");
}

static uint32_t argb_sample(size_t i) {
	return (uint32_t)(i * 0x9E3779B1u + 0x0BADF00Du);
}

static uint16_t to565(uint32_t p) {
	return (uint16_t)((p >> 8 & 0xf800) | (p >> 5 & 0x7e0) | (p >> 3 & 0x1f));
}

/* ARGB8888 words through the converting bit map (spike prototype "argb"): the GRAM must hold
   what the CPU's conversion gives. */
static void test_argb(void) {
	static uint32_t argb[3 * W] __attribute__((aligned(HAL_DCACHE_LINE)));
	const size_t n = sizeof(argb) / sizeof(argb[0]);

	for (size_t i = 0; i < n; i++)
		argb[i] = argb_sample(i);
	done_calls = 0;
	done_status = 1;
	tap_eq_u32("window", 0, (uint32_t)gram_at(0, 0));
	uint64_t t0 = hal_time_us();
	tap_eq_u32("argb", 0, (uint32_t)hal_dif_write_argb_async(argb, n, on_done, NULL));
	while (done_calls == 0 && hal_time_us() - t0 < 1000000u)
		hal_pmic_wdt_poll();
	tap_eq_u32("argb: done called once", 1, done_calls);
	tap_eq_u32("argb: done status", 0, (uint32_t)done_status);
	tap_eq_u32("argb: CSREG back to CS1, 1x8", DIF_CSREG_CS1 | DIF_CSREG_BSCONF_1x8BIT, DIF_CSREG);
	tap_diag("argb: %u pixels in %u us", (unsigned)n, (unsigned)(hal_time_us() - t0));
	if (!JBT) {
		tap_skip("argb GRAM read-back", "the emulator's SSD1286 and L2F50333T have no read");
		return;
	}
	bool ok = true;
	static const size_t at[] = {0, 1, W - 1, W, 2 * W + 17, 3 * W - 4};
	for (unsigned k = 0; k < sizeof(at) / sizeof(at[0]) && ok; k++) {
		uint16_t got[4];
		size_t i = at[k];
		ok = read_back((unsigned int)(i % W), (unsigned int)(i / W), got, 4);
		for (unsigned j = 0; j < 4 && ok && i + j < n; j++) {
			if (got[j] != to565(argb_sample(i + j))) {
				tap_diag("argb pixel %u: 0x%04x, expected 0x%04x", (unsigned)(i + j), got[j],
				        to565(argb_sample(i + j)));
				ok = false;
			}
		}
	}
	tap_ok(ok, "argb: GRAM holds the RGB565 of each ARGB8888 word");
}

/* The stock's matrix (doc/hw/display.md facts 53, 60, 66): per output byte the sum of the signed
   10-bit Q7 coefficients times (input byte - offset), shifted right by 7, clamped. */
static const uint32_t yuv_coeff[3] = {0x09540800u, 0x095F3B98u, 0x095000CCu};
static const uint32_t yuv_offset = 0x01020080u;

static int field(uint32_t reg, unsigned int col) {
	int v = (int)(reg >> (10 * col) & 0x3FF);
	return v >= 512 ? v - 1024 : v;
}

static uint16_t vuy_to565(uint32_t w) {
	uint32_t rgb = 0;
	for (unsigned int row = 0; row < 3; row++) {
		int sum = 0;
		for (unsigned int col = 0; col < 3; col++)
			sum += field(yuv_coeff[row], col) * ((int)(w >> (8 * col) & 0xFF) - field(yuv_offset, col));
		sum >>= 7;
		rgb |= (uint32_t)(sum < 0 ? 0 : sum > 255 ? 255 : sum) << (8 * row);
	}
	return to565(rgb);
}

static uint32_t vuy_sample(size_t i) {
	/* Every byte value over the run, some beyond video levels to reach both clamps. */
	return (uint32_t)(i % 256u) << 16 | (uint32_t)((i * 7u + 3u) % 256u) << 8 |
	       (uint32_t)((i * 13u + 101u) % 256u);
}

/* VUY words through the colour matrix (prototype "yuv"): the GRAM must hold the matrix's RGB565. */
static void test_vuy(void) {
	static uint32_t vuy[3 * W] __attribute__((aligned(HAL_DCACHE_LINE)));
	const size_t n = sizeof(vuy) / sizeof(vuy[0]);

	for (size_t i = 0; i < n; i++)
		vuy[i] = vuy_sample(i);
	done_calls = 0;
	done_status = 1;
	tap_eq_u32("window", 0, (uint32_t)gram_at(0, 0));
	uint64_t t0 = hal_time_us();
	tap_eq_u32("vuy", 0, (uint32_t)hal_dif_write_vuy_async(vuy, n, on_done, NULL));
	while (done_calls == 0 && hal_time_us() - t0 < 1000000u)
		hal_pmic_wdt_poll();
	tap_eq_u32("vuy: done called once", 1, done_calls);
	tap_eq_u32("vuy: done status", 0, (uint32_t)done_status);
	tap_eq_u32("vuy: COEFF_REG1", yuv_coeff[0], DIF_COEFF_REG1);
	tap_eq_u32("vuy: OFFSET", yuv_offset, DIF_OFFSET);
	tap_eq_u32("vuy: CSREG back to CS1, 1x8 (no GRACMD)", DIF_CSREG_CS1 | DIF_CSREG_BSCONF_1x8BIT,
	        DIF_CSREG);
	tap_diag("vuy: %u pixels in %u us", (unsigned)n, (unsigned)(hal_time_us() - t0));
	if (!JBT) {
		tap_skip("vuy GRAM read-back", "the emulator's SSD1286 and L2F50333T have no read");
		return;
	}
	bool ok = true;
	static const size_t at[] = {0, 1, W - 1, W, 2 * W + 17, 3 * W - 4};
	for (unsigned k = 0; k < sizeof(at) / sizeof(at[0]) && ok; k++) {
		uint16_t got[4];
		size_t i = at[k];
		ok = read_back((unsigned int)(i % W), (unsigned int)(i / W), got, 4);
		for (unsigned j = 0; j < 4 && ok && i + j < n; j++) {
			if (got[j] != vuy_to565(vuy_sample(i + j))) {
				tap_diag("vuy pixel %u (0x%06lx): 0x%04x, expected 0x%04x", (unsigned)(i + j),
				        (unsigned long)vuy_sample(i + j), got[j], vuy_to565(vuy_sample(i + j)));
				ok = false;
			}
		}
	}
	tap_ok(ok, "vuy: GRAM holds the matrix's RGB565 of each VUY word");
	tap_eq_u32("vuy: black (16, 128, 128)", 0x0000, vuy_to565(0x108080u));
	tap_eq_u32("vuy: white (235, 128, 128)", 0xFFFF, vuy_to565(0xEB8080u));
}

/* Simulate timeout with the last packet out but its completion still pending. */
static void test_cancel(void) {
	tap_eq_u32("cancel window", 0, (uint32_t)gram_at(0, 0));
	done_calls = 0;
	hal_irq_disable(VIC_DMAC_CH1_IRQ);
	int ret = hal_dif_write_pixels_async(px, W, on_done, NULL);
	uint64_t start = hal_time_us();
	while (!(DMAC_RAW_TC_STATUS & (1u << 1)) && hal_time_us() - start < 100000u)
		hal_pmic_wdt_poll();
	bool pending = (DMAC_RAW_TC_STATUS & (1u << 1)) != 0;
	bool cancelled = hal_dif_cancel();
	hal_irq_enable(VIC_DMAC_CH1_IRQ);
	tap_eq_u32("cancel transfer started", 0, (uint32_t)ret);
	tap_ok(pending && cancelled, "cancel pending completion");
	tap_ok(!hal_dif_busy() && !hal_dif_cancel(), "idle after cancellation");
	tap_eq_u32("cancel suppresses callback", 0, done_calls);
	tap_eq_u32("cancel restores command mode", DIF_CSREG_CS1 | DIF_CSREG_BSCONF_1x8BIT, DIF_CSREG);
	/* The DIF set up again from scratch (doc/hw/display.md fact 74). */
	tap_ok((DMAC_CH_CONFIG(1) & DMAC_CH_CONFIG_ENABLE) == 0, "cancel: DMA channel 1 off");
	tap_eq_u32("cancel: identity bit map", 0x14830820u, DIF_BMREG0);
	tap_eq_u32("cancel: DIF running", DIF_RUNCTRL_RUN, DIF_RUNCTRL & DIF_RUNCTRL_RUN);
	tap_eq_u32("cancel: frame timing", JBT ? 0x00000400u : L2F ? 0x00010600u : 0x00001000u,
	        DIF_LCDTIM1);
	tap_eq_u32("cancel: IMSC", 0xF0u, DIF_IMSC);
}

static void test_blocking_and_errors(void) {
	for (size_t i = 0; i < W; i++)
		px[i] = sample(i);
	tap_eq_u32("window", 0, (uint32_t)gram_at(0, 0));
	tap_eq_u32("missing pixel buffer", (uint32_t)-EINVAL,
	        (uint32_t)hal_dif_write_pixels_async(NULL, 1, on_done, NULL));
	tap_eq_u32("oversize word transfer", (uint32_t)-EINVAL,
	        (uint32_t)hal_dif_write_vuy_async((const uint32_t *)px, SIZE_MAX, on_done, NULL));
	tap_eq_u32("blocking write of one line", 0, (uint32_t)hal_dif_write_pixels(px, W));
	tap_eq_u32("one pixel (CPU only)", 0, (uint32_t)hal_dif_write_pixels(px, 1));
	tap_eq_u32("misaligned buffer", (uint32_t)-EINVAL,
	        (uint32_t)hal_dif_write_pixels_async(px + 1, 4, on_done, NULL));
	tap_eq_u32("no callback", (uint32_t)-EINVAL,
	        (uint32_t)hal_dif_write_pixels_async(px, 4, NULL, NULL));
}

HALTEST_SUITE(dif) {
	test_init();
	test_strap();
	test_vd_loopback();
	test_bytes_and_id();
	test_dma(4 * hal_dif_packet_words() + 1001, "three packets, odd count");
	test_dma(2 * hal_dif_packet_words(), "exactly one packet");
	test_argb();
	test_vuy();
	test_cancel();
	test_blocking_and_errors();
	/* hal_dif keeps its handler (hal/os.h has no detach); the source is masked again. */
	hal_irq_disable(VIC_DMAC_CH1_IRQ);
}
