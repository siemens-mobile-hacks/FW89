/* SPDX-License-Identifier: MIT */
/* EL71/E71, single-frame path. Register evidence in doc/hw/camera-stock.md. */
#include <errno.h>
#include <board.h>
#include <pmb887x.h>
#include <hal/camera.h>
#include <hal/os.h>
#include "sensor.h"
#if __has_include("fw89_camera.h")
#include "fw89_camera.h"
#endif

#define CIF_REG(off) MMIO32(CIF_BASE + (off))
#define CONTROL      CIF_REG(0x20)
#define INPUT        CIF_REG(0x24)
#define STATUS       CIF_REG(0x28)
#define PENDING      CIF_REG(0xa8)
#define FRAME        2u
#define ERROR        4u

static uint8_t *buffer;
static bool owned, stalled;
static uint32_t saved[14];
static const struct camera_script *detected;

static const struct camera_script *candidates(void) {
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

static void mclk(uint32_t divider, bool on) {
	hal_irqstate_t irq = hal_irq_save();
	uint32_t clock = CGU_CON3 & ~(CGU_CON3_CLKOUT2_CLKDIV | CGU_CON3_CLKOUT2_EN);
	if (on) {
		CGU_OSC |= CGU_OSC_PHASE4_POWER_UP | CGU_OSC_PHASE4_BYPASS_N;
		CGU_CON3 = clock | divider | CGU_CON3_CLKOUT2_EN;
	} else {
		CGU_CON3 = clock;
		if ((clock & CGU_CON3_MMCI_CLKSEL) == CGU_CON3_MMCI_CLKSEL_DISABLE)
			CGU_OSC &= ~(CGU_OSC_PHASE4_POWER_UP | CGU_OSC_PHASE4_BYPASS_N);
	}
	hal_irq_restore(irq);
}

static void acknowledge(uint32_t events) {
	CIF_REG(0xac) = events;
	(void)CIF_REG(0xac);
}

static void clear_sources(void) {
	hal_irqstate_t irq = hal_irq_save();
	CIF_REG(0xa4) = 7;
	(void)CIF_REG(0xa4);
	(void)VIC_ID;
	acknowledge(7);
	hal_irq_restore(irq);
	CIF_REG(0x90) &= ~7u;
	CIF_REG(0x98) |= 7;
}

static void pins(bool acquire) {
	for (unsigned i = 0; i < 14; i++) {
		unsigned pin = i == 13 ? GPIO_CIF_PD : GPIO_CIF_D0 + i;
		if (acquire)
			saved[i] = GPIO_PIN(pin);
		GPIO_PIN(pin) |= GPIO_ENAQ_ON;
		GPIO_PIN(pin) = acquire ? (i < 8 ? 0x11 : i < 11 ? 1 : i == 11 ? 0x10 : 0x500) : saved[i];
	}
}

static int power_up(bool probe) {
	pins(true);
	CIF_CLC = (CIF_CLC & 0xff003e) | 0x100;
	uint32_t id = CIF_ID;
	if (id != 0xf052c012) {
		hal_log(HAL_LOG_ERR, "camera: unexpected CIF ID %08lx", (unsigned long)id);
		pins(false);
		return -ENODEV;
	}
	INPUT = (INPUT & 0x7ef) | 0x10;
	INPUT &= 0x7f9;
	INPUT = (INPUT & 0x3ff) | 0x400;
	INPUT = (INPUT & 0x7fe) | 1;
	INPUT = (INPUT & 0x67f) | 0x100;
	CONTROL = (CONTROL & 0xf1f) | 0x80;
	CONTROL &= 0xdff;
	CONTROL = (CONTROL & 0x3ff) | 0x800;
	clear_sources();
	CIF_REG(0x90) |= 6;
	CIF_REG(0xa4) |= 7;
	mclk(0, false);
	GPIO_PIN(GPIO_CIF_PD) |= GPIO_DATA_HIGH;
	mclk(!probe && detected->id == 10 ? CGU_CON3_CLKOUT2_CLKDIV_DIV2 : CGU_CON3_CLKOUT2_CLKDIV_DIV8,
	        true);
	hal_msleep(probe ? 148 : 97);
	return 0;
}

static int drain(void) {
	CONTROL &= 0xff9;
	uint64_t start = hal_time_us();
	while (STATUS & BIT(16)) {
		if (hal_time_us() - start >= 500000) {
			hal_log(HAL_LOG_ERR, "camera: CIF drain timed out, restart required");
			stalled = true;
			return -ETIMEDOUT;
		}
		hal_msleep(1);
	}
	return 0;
}

static int power_down(void) {
	mclk(0, false);
	GPIO_PIN(GPIO_CIF_PD) &= ~GPIO_DATA_HIGH;
	int ret = drain();
	clear_sources();
	pins(false);
	return ret;
}

static void release(void) {
	hal_irqstate_t irq = hal_irq_save();
	owned = false;
	hal_irq_restore(irq);
}

int hal_camera_open(void) {
	const struct camera_script *list = candidates();
	if (!list)
		return -ENODEV;
	hal_irqstate_t irq = hal_irq_save();
	if (owned || stalled) {
		hal_irq_restore(irq);
		return -EBUSY;
	}
	owned = true;
	hal_irq_restore(irq);

	int ret;
	if (!detected) {
		ret = power_up(true);
		if (ret)
			goto fail;
		ret = camera_probe(list, &detected);
		int stop = power_down();
		if (!ret)
			ret = stop;
		if (ret)
			goto fail;
		hal_log(HAL_LOG_INFO, "camera: sensor %u", detected->id);
	}
	if (!buffer)
		buffer = hal_dma_alloc(HAL_CAMERA_BYTES);
	if (!buffer || !hal_dma_reachable(buffer, HAL_CAMERA_BYTES)) {
		ret = -ENOMEM;
		goto fail;
	}
	ret = power_up(false);
	if (ret)
		goto fail;
	ret = camera_program(detected);
	if (!ret)
		return 0;
	power_down();
	detected = NULL;
fail:
	release();
	return ret;
}

int hal_camera_close(void) {
	if (!owned)
		return -EINVAL;
	int ret = power_down();
	release();
	return ret;
}

int hal_camera_frame(const uint8_t **planes) {
	if (!planes || !owned || stalled)
		return -EINVAL;
	*planes = NULL;
	int ret = drain();
	if (ret)
		return ret;
	/* Geometry row 2, 4:3 crop. Mode 3 leaves the sensor defaults in place. */
	CIF_REG(0x80) = 0;
	CIF_REG(0x84) = 32;
	CIF_REG(0x88) = 1280;
	CIF_REG(0x8c) = 960;
	CONTROL = (CONTROL & 0xeff) | 0x100;
	CIF_REG(0x70) = (HAL_CAMERA_WIDTH << 22) / 1280;
	CIF_REG(0x74) = (HAL_CAMERA_HEIGHT << 22) / 960;
	CIF_REG(0x48) = HAL_CAMERA_WIDTH;
	CIF_REG(0x7c) = HAL_CAMERA_WIDTH;
	CONTROL = (CONTROL & 0xfef) | 0x10;
	CONTROL = (CONTROL & 0xf1f) | (2 << 5);
	INPUT = (INPUT & 0x67f) | 0x100;
	CONTROL = (CONTROL & 0x3ff) | 0x400;
	CONTROL &= 0xdff;
	hal_dcache_clean(buffer, HAL_CAMERA_BYTES);
	hal_dcache_invalidate(buffer, HAL_CAMERA_BYTES);
	CONTROL = (CONTROL & 0xff9) | (2 << 1);
	uint32_t base = (uint32_t)(uintptr_t)buffer;
	CIF_REG(0x2c) = base;
	CIF_REG(0x30) = base + HAL_CAMERA_WIDTH * HAL_CAMERA_HEIGHT;
	CIF_REG(0x34) = base + HAL_CAMERA_WIDTH * HAL_CAMERA_HEIGHT * 5 / 4;
	CIF_REG(0x38) = HAL_CAMERA_BYTES;
	acknowledge(7);
	CONTROL = (CONTROL & 0xff9) | (1 << 1);
	uint64_t start = hal_time_us();
	for (;;) {
		uint32_t pending = PENDING & 7;
		if (pending)
			acknowledge(pending);
		if (pending & ERROR) {
			hal_log(HAL_LOG_ERR, "camera: CIF error %lx", (unsigned long)CIF_REG(0x94));
			ret = -EIO;
			break;
		}
		if (pending & FRAME)
			break;
		if (hal_time_us() - start >= 1000000) {
			hal_log(HAL_LOG_ERR, "camera: frame timeout ctrl=%lx status=%lx pending=%lx",
			        (unsigned long)CONTROL, (unsigned long)STATUS, (unsigned long)PENDING);
			ret = -ETIMEDOUT;
			break;
		}
		hal_msleep(1);
	}
	if (drain())
		return -ETIMEDOUT;
	if (!ret) {
		hal_dcache_invalidate(buffer, HAL_CAMERA_BYTES);
		*planes = buffer;
	}
	return ret;
}
