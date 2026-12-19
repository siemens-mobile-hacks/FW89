/* SPDX-License-Identifier: MIT */
/* EL71/E71: siecamera's port (pins, supply, CLKOUT2, camera I2C pair, cache) and the sensors'
 * startup tables of this build. Register evidence in doc/hw/camera-stock.md. */
#include <errno.h>
#include <stdarg.h>
#include <board.h>
#include <pmb887x.h>
#include <siecamera.h>
#include <hal/camera.h>
#include <hal/os.h>
#include "camera_bus.h"
#if __has_include("fw89_camera.h")
#include "fw89_camera.h"
#endif

static uint32_t saved[14];

static const struct siecamera_script *candidates(void) {
#ifdef CAMERA_EL71
	if (fw89_board_is(FW89_PHONE_EL71))
		return CAMERA_EL71;
#endif
#ifdef CAMERA_E71
	if (fw89_board_is(FW89_PHONE_E71))
		return CAMERA_E71;
#endif
	return NULL;
}

static uint32_t rd(void *ctx, unsigned off) {
	(void)ctx;
	return MMIO32(CIF_BASE + off);
}

static void wr(void *ctx, unsigned off, uint32_t v) {
	(void)ctx;
	MMIO32(CIF_BASE + off) = v;
}

/* A08719CC: D0-D7 0x11, PCLK/HSYNC/VSYNC 0x1, MCLK 0x10, GPIO90 and the supply gate 0x500. */
static void pins(void *ctx, bool acquire) {
	(void)ctx;
	for (unsigned i = 0; i < 14; i++) {
		unsigned pin = i == 13 ? GPIO_CIF_PD : GPIO_CIF_D0 + i;
		if (acquire)
			saved[i] = GPIO_PIN(pin);
		GPIO_PIN(pin) |= GPIO_ENAQ_ON;
		GPIO_PIN(pin) = acquire ? (i < 8 ? 0x11 : i < 11 ? 1 : i == 11 ? 0x10 : 0x500) : saved[i];
	}
}

static void supply(void *ctx, bool on) {
	(void)ctx;
	if (on)
		GPIO_PIN(GPIO_CIF_PD) |= GPIO_DATA_HIGH;
	else
		GPIO_PIN(GPIO_CIF_PD) &= ~GPIO_DATA_HIGH;
}

/* CLKOUT2 from PHASE4 (96 MHz): 12 MHz probe and OmniVision, 48 MHz Micron (A0522578). */
static void mclk(void *ctx, uint32_t hz) {
	(void)ctx;
	hal_irqstate_t irq = hal_irq_save();
	uint32_t clock = CGU_CON3 & ~(CGU_CON3_CLKOUT2_CLKDIV | CGU_CON3_CLKOUT2_EN);
	if (hz) {
		uint32_t div = hz >= 48000000 ? CGU_CON3_CLKOUT2_CLKDIV_DIV2 : CGU_CON3_CLKOUT2_CLKDIV_DIV8;
		CGU_OSC |= CGU_OSC_PHASE4_POWER_UP | CGU_OSC_PHASE4_BYPASS_N;
		CGU_CON3 = clock | div | CGU_CON3_CLKOUT2_EN;
	} else {
		CGU_CON3 = clock;
		if ((clock & CGU_CON3_MMCI_CLKSEL) == CGU_CON3_MMCI_CLKSEL_DISABLE)
			CGU_OSC &= ~(CGU_OSC_PHASE4_POWER_UP | CGU_OSC_PHASE4_BYPASS_N);
	}
	hal_irq_restore(irq);
}

static int i2c(void *ctx, uint8_t addr, uint8_t reg, bool read, uint8_t *data, size_t n) {
	(void)ctx;
	return camera_transfer(addr, reg, read, data, n);
}

static unsigned long lock(void *ctx) {
	(void)ctx;
	return (unsigned long)hal_irq_save();
}

static void unlock(void *ctx, unsigned long state) {
	(void)ctx;
	hal_irq_restore((hal_irqstate_t)state);
}

static void irq_sync(void *ctx) {
	(void)ctx;
	(void)VIC_ID;
}

static void clean(void *ctx, const void *p, size_t n) {
	(void)ctx;
	hal_dcache_clean(p, n);
}

static void invalidate(void *ctx, void *p, size_t n) {
	(void)ctx;
	hal_dcache_invalidate(p, n);
}

static uint32_t dma_address(void *ctx, const void *p) {
	(void)ctx;
	return (uint32_t)(uintptr_t)p;
}

static uint64_t time_us(void *ctx) {
	(void)ctx;
	return hal_time_us();
}

static void sleep_ms(void *ctx, uint32_t ms) {
	(void)ctx;
	hal_msleep(ms);
}

static void log_line(void *ctx, enum siecamera_log level, const char *fmt, ...) {
	(void)ctx;
	static const enum hal_log_level levels[] = {HAL_LOG_ERR, HAL_LOG_WARN, HAL_LOG_INFO};
	va_list ap;
	va_start(ap, fmt);
	hal_vlog(levels[level], fmt, ap);
	va_end(ap);
}

static const struct siecamera_port port = {NULL, rd, wr, pins, supply, mclk, i2c, lock, unlock,
        irq_sync, clean, invalidate, dma_address, time_us, sleep_ms, log_line};

struct siecamera *hal_camera(void) {
	static struct siecamera camera;
	const struct siecamera_script *list = candidates();
	if (!list)
		return NULL;
	if (!camera.port) {
		camera.port = &port;
		camera.candidates = list;
	}
	return &camera;
}
