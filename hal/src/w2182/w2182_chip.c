/* SPDX-License-Identifier: MIT */
/*
 * hal/w2182 on the hardware: the sequences of w2182_seq.c on the SGOLD2's GPIO pins, the MMICIF
 * and its W2182 window. Hardware-unverified: the emulator has no W2182
 * (doc/emu-gaps/2026-12-06-s75-w2182-missing.md, doc/emu-gaps/2026-12-07-s75-w2182-host-bus.md).
 */
#include <errno.h>
#include <stddef.h>

#include <board.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/w2182.h>
#include <pmb887x.h>

#include "w2182-internal.h"

#ifdef FW89_BOARD_S75
_Static_assert(W2182_PIN_RESET == GPIO_CLKOUT2 && W2182_PIN_BYPASS == GPIO_CIF_HSYNC, "pins");
_Static_assert(W2182_PIN_MM_EN == FW89_GPIO_MM_EN && W2182_PIN_CIF_PD == GPIO_CIF_PD, "pins");
_Static_assert(W2182_PIN_MM_INT0 == GPIO_CIF_RESET && W2182_PIN_MM_INT1 == GPIO_DSPIN1, "pins");

/* GPIO 61's output function ALT1 is the CGU's CLK32 (bsp pmb8876.cfg). */
static void clk32(bool on) {
	if (on) {
		hal_gpio_config(GPIO_DSPIN0, HAL_GPIO_OUT_ALT(1));
		CGU_CON2 |= CGU_CON2_CLK32K_EN;
	} else {
		CGU_CON2 &= ~CGU_CON2_CLK32K_EN;
	}
}

static uint32_t mmicif_read(uint32_t off) {
	return MMIO32(MMICIF_BASE + off);
}

static void mmicif_write(uint32_t off, uint32_t value) {
	MMIO32(MMICIF_BASE + off) = value;
}

static void bus_write16(uint32_t off, uint16_t value) {
	*(volatile uint16_t *)(MMICIF_MMAP_BASE + off) = value;
}

static uint16_t bus_read16(uint32_t off) {
	return *(volatile uint16_t *)(MMICIF_MMAP_BASE + off);
}

static void bus_write32(uint32_t off, uint32_t value) {
	MMIO32(MMICIF_MMAP_BASE + off) = value;
}

static uint32_t bus_read32(uint32_t off) {
	return MMIO32(MMICIF_MMAP_BASE + off);
}

static const struct w2182_io io = {
        .pin_config = hal_gpio_config,
        .pin_write = hal_gpio_write,
        .clk32 = clk32,
        .mmicif_read = mmicif_read,
        .mmicif_write = mmicif_write,
        .bus_write16 = bus_write16,
        .bus_read16 = bus_read16,
        .bus_write32 = bus_write32,
        .bus_read32 = bus_read32,
        .sleep_ms = hal_msleep,
        .time_us = hal_time_us,
};

static bool chip_ok;
static bool flash_held_off;

int hal_w2182_power_up(uint32_t *id) {
	/* The reset pulse puts GPIO3 back at its reset state. */
	flash_held_off = false;
	const int ret = w2182_seq_power_up(&io, id);
	chip_ok = ret == 0;
	return ret;
}

int hal_w2182_gpio_safe(uint32_t *gpio_0_15, uint32_t *gpio_16_31) {
	if (!chip_ok)
		return -ENODEV;
	const int ret = w2182_seq_gpio_safe(&io, gpio_0_15, gpio_16_31);
	flash_held_off = ret == 0;
	return ret;
}

bool hal_w2182_flash_held_off(void) {
	return flash_held_off;
}

int hal_w2182_read(uint32_t reg, uint32_t *value) {
	if (!chip_ok)
		return -ENODEV;
	return w2182_seq_read(&io, reg, value);
}

int hal_w2182_write(uint32_t reg, uint32_t value) {
	if (!chip_ok)
		return -ENODEV;
#ifdef FW89_RAMBOOT
	if (!w2182_write_allowed(reg, value)) {
		hal_log(HAL_LOG_ERR, "w2182: refused 0x%03lx = 0x%08lx (no stock trace)",
		        (unsigned long)reg, (unsigned long)value);
		return -EPERM;
	}
#endif
	w2182_seq_write(&io, reg, value);
	return 0;
}

void hal_w2182_power_down(void) {
	chip_ok = false;
	flash_held_off = false;
	w2182_seq_power_down(&io);
}

int hal_w2182_hold_flash_off(struct hal_w2182_report *r) {
	struct hal_w2182_report local;

	if (!r)
		r = &local;
	flash_held_off = false;
	const int ret = w2182_seq_hold_flash_off(&io, r);
	/* On a failure the sequence powered the chip down. */
	chip_ok = ret == 0;
	flash_held_off = ret == 0;
	return ret;
}

#else

int hal_w2182_power_up(uint32_t *id) {
	if (id)
		*id = 0;
	return -ENODEV;
}

int hal_w2182_gpio_safe(uint32_t *gpio_0_15, uint32_t *gpio_16_31) {
	if (gpio_0_15)
		*gpio_0_15 = 0;
	if (gpio_16_31)
		*gpio_16_31 = 0;
	return -ENODEV;
}

bool hal_w2182_flash_held_off(void) {
	return false;
}

int hal_w2182_read(uint32_t reg, uint32_t *value) {
	(void)reg;
	*value = 0;
	return -ENODEV;
}

int hal_w2182_write(uint32_t reg, uint32_t value) {
	(void)reg;
	(void)value;
	return -ENODEV;
}

void hal_w2182_power_down(void) {
}

int hal_w2182_hold_flash_off(struct hal_w2182_report *r) {
	if (r) {
		r->power_up = -ENODEV;
		r->gpio = -ENODEV;
		r->id = 0;
		r->gpio_0_15 = 0;
		r->gpio_16_31 = 0;
	}
	return -ENODEV;
}

#endif
