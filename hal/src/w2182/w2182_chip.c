/* SPDX-License-Identifier: MIT */
/*
 * hal/w2182 on the hardware: the sequences of w2182_seq.c on the SGOLD2's GPIO pins, the MMICIF
 * and its W2182 window.
 */
#include <errno.h>
#include <stddef.h>
#include <stdio.h>

#include <board.h>
#include <hal/clk32.h>
#include <hal/gpio.h>
#include <hal/light.h>
#include <hal/os.h>
#include <hal/w2182.h>
#include <pmb887x.h>

#include "w2182-internal.h"

#if FW89_IMAGE_HAS_S75
/* Only the S75 has the chip: what acts without it having been found asks for the board. */
#define NOT_S75 (!fw89_board_is(FW89_PHONE_S75))

_Static_assert(W2182_PIN_RESET == GPIO_CLKOUT2 && W2182_PIN_BYPASS == GPIO_CIF_HSYNC, "pins");
_Static_assert(W2182_PIN_MM_EN == FW89_GPIO_MM_EN && W2182_PIN_CIF_PD == GPIO_CIF_PD, "pins");
_Static_assert(W2182_PIN_MM_INT0 == GPIO_CIF_RESET && W2182_PIN_MM_INT1 == GPIO_DSPIN1, "pins");

/* One hold on CLK32 however often the sequences ask; the BRF6150 may hold it too. */
static bool clk32_held;

static void clk32(bool on) {
	if (on == clk32_held)
		return;
	clk32_held = on;
	if (on)
		hal_clk32_request();
	else
		hal_clk32_release();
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

static void bus_read32s(uint32_t off, uint32_t *out, unsigned int n) {
	const volatile uint32_t *port = &MMIO32(MMICIF_MMAP_BASE + off);

	for (; n >= 4; n -= 4, out += 4) {
		out[0] = *port;
		out[1] = *port;
		out[2] = *port;
		out[3] = *port;
	}
	while (n--)
		*out++ = *port;
}

static void bus_write8(uint32_t off, uint8_t value) {
	*(volatile uint8_t *)(MMICIF_MMAP_BASE + off) = value;
}

static uint8_t bus_read8(uint32_t off) {
	return *(volatile uint8_t *)(MMICIF_MMAP_BASE + off);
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
        .bus_read32s = bus_read32s,
        .bus_write8 = bus_write8,
        .bus_read8 = bus_read8,
        .sleep_ms = hal_msleep,
        .time_us = hal_time_us,
};

const struct w2182_io *w2182_host_bus(void) {
	return &io;
}

static bool chip_ok;
static bool flash_verified, torch;
static bool bypassed;

/* After writes the stock makes before its GPIO block: GPIO3 must still read as held low. */
static int recheck_flash(uint32_t *gpio_0_15) {
	uint32_t lo = 0;
	int ret = w2182_seq_read(&io, HAL_W2182_REG_GPIO_0_15, &lo);

	if (gpio_0_15)
		*gpio_0_15 = lo;
	uint32_t wanted = HAL_W2182_GPIO3_OE | (torch ? HAL_W2182_GPIO3_LEVEL : 0);
	if (!ret && (lo & (HAL_W2182_GPIO3_OE | HAL_W2182_GPIO3_LEVEL)) != wanted)
		ret = -EIO;
	flash_verified = flash_verified && ret == 0;
	/* The boost may already be on (the display's backlight): off before anything else. */
	if (ret < 0)
		(void)hal_light_boost_off();
	return ret;
}

int hal_w2182_power_up(uint32_t *id) {
	/* The reset pulse puts GPIO3 back at its reset state. */
	torch = false;
	flash_verified = false;
	bypassed = false;
	if (NOT_S75 || hal_light_boost_off() < 0) {
		if (id)
			*id = 0;
		chip_ok = false;
		return NOT_S75 ? -ENODEV : -EIO;
	}
	const int ret = w2182_seq_power_up(&io, id);
	chip_ok = ret == 0;
	return ret;
}

int hal_w2182_gpio_safe(uint32_t *gpio_0_15, uint32_t *gpio_16_31) {
	if (!chip_ok)
		return -ENODEV;
	if (bypassed)
		return -EBUSY;
	const int ret = w2182_seq_gpio_safe(&io, gpio_0_15, gpio_16_31);
	torch = false;
	flash_verified = ret == 0;
	return ret;
}

bool hal_w2182_flash_held_off(void) {
	return flash_verified && !torch;
}

bool hal_w2182_boost_safe(void) {
	return flash_verified && (!torch || hal_light_torch_on());
}

int hal_w2182_torch(bool enable) {
	if (!chip_ok || !flash_verified || !bypassed) {
		if (!enable) {
			flash_verified = false;
			(void)hal_light_boost_off();
		}
		return -ENODEV;
	}
	int ret = hal_w2182_bypass(false);
	uint32_t pins = 0, triggers = 0;
	if (!ret)
		ret = hal_w2182_read(HAL_W2182_REG_GPIO_16_31, &triggers);
	/* GPIO17 and 18 must be outputs at zero. Never change the flash trigger. */
	if (!ret && (triggers & 0x00060006u) != 0x00060000u)
		ret = -EIO;
	if (!ret)
		ret = hal_w2182_read(HAL_W2182_REG_GPIO_0_15, &pins);
	if (!ret) {
		uint32_t next = enable ? pins | HAL_W2182_GPIO3_LEVEL : pins & ~HAL_W2182_GPIO3_LEVEL;
		ret = hal_w2182_write(HAL_W2182_REG_GPIO_0_15, next);
		if (!ret) {
			torch = enable;
			ret = recheck_flash(NULL);
		}
	}
	int back = hal_w2182_bypass(true);
	if (!ret)
		ret = back;
	if (ret && flash_verified) {
		flash_verified = false;
		(void)hal_light_boost_off();
	}
	return ret;
}

int hal_w2182_read(uint32_t reg, uint32_t *value) {
	if (!chip_ok)
		return -ENODEV;
	if (bypassed)
		return -EBUSY;
	return w2182_seq_read(&io, reg, value);
}

int hal_w2182_write(uint32_t reg, uint32_t value) {
	if (!chip_ok)
		return -ENODEV;
	if (bypassed)
		return -EBUSY;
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
	torch = false;
	flash_verified = false;
	bypassed = false;
	if (NOT_S75)
		return;
	/* Without VBOOST confirmed off the chip stays as it is: its reset would free GPIO3. */
	if (hal_light_boost_off() < 0) {
		hal_log(HAL_LOG_ERR, "w2182: power-down skipped: boost not confirmed off");
		return;
	}
	w2182_seq_power_down(&io);
}

int hal_w2182_panel_detect(struct hal_w2182_panel *p) {
	if (!chip_ok)
		return -ENODEV;
	if (bypassed)
		return -EBUSY;
	int ret = w2182_seq_panel_detect(&io, p);
	const int check = recheck_flash(&p->gpio_0_15);
	return ret < 0 ? ret : check;
}

int hal_w2182_panel_reset_release(void) {
	if (!chip_ok)
		return -ENODEV;
	if (bypassed)
		return -EBUSY;
	w2182_seq_panel_reset_release(&io);
	return recheck_flash(NULL);
}

int hal_w2182_stage(enum hal_w2182_stage stage) {
	if (!chip_ok)
		return -ENODEV;
	if (bypassed)
		return -EBUSY;
	const int ret = w2182_seq_stage(&io, stage);
	const int check = recheck_flash(NULL);
	return ret < 0 ? ret : check;
}

int hal_w2182_bypass(bool on) {
	if (!chip_ok)
		return -ENODEV;
	if (on != bypassed)
		w2182_seq_bypass(&io, on);
	bypassed = on;
	/* Back on the host bus: 0x41C can be read again. */
	return on ? 0 : recheck_flash(NULL);
}

bool hal_w2182_bypassed(void) {
	return bypassed;
}

int hal_w2182_pins(struct hal_w2182_pins *p) {
	static const uint8_t i2s[] = {GPIO_I2S2_CLK0, GPIO_I2S2_RX, GPIO_I2S2_TX, GPIO_I2S2_WA0,
	        GPIO_I2S2_CLK1, GPIO_I2S2_WA1};

	if (NOT_S75) {
		*p = (struct hal_w2182_pins){0};
		return -ENODEV;
	}
	p->powered = chip_ok;
	p->bypassed = bypassed;
	p->con2 = CGU_CON2;
	p->clk32 = (p->con2 & CGU_CON2_CLK32K_EN) != 0;
	p->clk32_pin = hal_gpio_get_config(GPIO_DSPIN0);
	p->dif_bypass = hal_gpio_get_config(W2182_PIN_BYPASS);
	p->reset = hal_gpio_get_config(W2182_PIN_RESET);
	p->mm_en = hal_gpio_get_config(W2182_PIN_MM_EN);
	for (size_t i = 0; i < sizeof(i2s); i++)
		p->i2s[i] = hal_gpio_get_config(i2s[i]);
	return 0;
}

#define W2182_STOCK_SNAPSHOT 0

static int snapshot_ret = -ENODATA;
static uint32_t snapshot_id;
static uint32_t snapshot_values[W2182_DUMP_REGS];

/* Only once, and only if the chip is powered and out of reset (MM_EN and DIF_RESET high). */
static void take_snapshot(void) {
	static bool taken;
	const bool mm_en = hal_gpio_get_config(W2182_PIN_MM_EN) & HAL_GPIO_HIGH;
	const bool released = hal_gpio_get_config(W2182_PIN_RESET) & HAL_GPIO_HIGH;

	if (taken)
		return;
	taken = true;
	if (!mm_en || !released)
		return;
	/* The stock's MMICIF set-up, logged before any access to the chip. */
	hal_log(HAL_LOG_WARN,
	        "w2182-stock: mmicif clc=%08lx config=%08lx 2c=%08lx 44=%08lx 48=%08lx 4c=%08lx "
	        "50=%08lx 54=%08lx",
	        (unsigned long)io.mmicif_read(W2182_MMICIF_CLC),
	        (unsigned long)io.mmicif_read(W2182_MMICIF_CONFIG),
	        (unsigned long)io.mmicif_read(W2182_MMICIF_2C),
	        (unsigned long)io.mmicif_read(W2182_MMICIF_44),
	        (unsigned long)io.mmicif_read(W2182_MMICIF_48),
	        (unsigned long)io.mmicif_read(W2182_MMICIF_4C),
	        (unsigned long)io.mmicif_read(W2182_MMICIF_50),
	        (unsigned long)io.mmicif_read(W2182_MMICIF_54));
	snapshot_ret = w2182_seq_snapshot(&io, &snapshot_id, snapshot_values);
	hal_log(HAL_LOG_WARN, "w2182-stock: %d id=0x%08lx regs=%u", snapshot_ret,
	        (unsigned long)snapshot_id, W2182_DUMP_REGS);
	/* Also on the console now: after the memory card boot it may not take commands. */
	for (size_t i = 0; snapshot_ret == 0 && i < W2182_DUMP_REGS; i += 4) {
		char line[64];
		size_t len = 0;

		for (size_t j = i; j < i + 4 && j < W2182_DUMP_REGS; j++)
			len += (size_t)snprintf(line + len, sizeof(line) - len, " %04x=%08lx",
			        w2182_dump_regs[j], (unsigned long)snapshot_values[j]);
		hal_log(HAL_LOG_WARN, "w2182-stock:%s", line);
	}
}

int hal_w2182_snapshot(const uint16_t **regs, const uint32_t **values, size_t *n, uint32_t *id) {
	*regs = w2182_dump_regs;
	*values = snapshot_values;
	*n = W2182_DUMP_REGS;
	*id = snapshot_id;
	return snapshot_ret;
}

int hal_w2182_dump(uint32_t *values, size_t n) {
	if (!chip_ok)
		return -ENODEV;
	if (n > W2182_DUMP_REGS)
		n = W2182_DUMP_REGS;
	const bool was_bypassed = bypassed;
	int ret = 0;

	if (was_bypassed && (ret = hal_w2182_bypass(false)) < 0)
		return ret;
	for (size_t i = 0; i < n && ret == 0; i++)
		ret = w2182_seq_read(&io, w2182_dump_regs[i], &values[i]);
	if (was_bypassed)
		(void)hal_w2182_bypass(true);
	return ret;
}

int hal_w2182_hold_flash_off(struct hal_w2182_report *r) {
	struct hal_w2182_report local;

	if (!r)
		r = &local;
	torch = false;
	flash_verified = false;
	bypassed = false;
	if (NOT_S75) {
		r->power_up = -ENODEV;
		r->gpio = -ENODEV;
		r->id = 0;
		r->gpio_0_15 = 0;
		r->gpio_16_31 = 0;
		chip_ok = false;
		return -ENODEV;
	}
	/*
	 * FW89 may start from a running stock (the memory card boot) with VBOOST on and the chip set
	 * up; the power-up's reset would then light the flash LED (doc/hw/board-s75.md fact 47).
	 */
	if (hal_light_boost_off() < 0) {
		r->power_up = -EIO;
		r->gpio = -EIO;
		r->id = 0;
		r->gpio_0_15 = 0;
		r->gpio_16_31 = 0;
		chip_ok = false;
		return -EIO;
	}
	/* Off: on the owner's S75 every read of the chip as the stock left it was a data abort
	 * (doc/hw/w2182.md facts 59-60). */
	if (W2182_STOCK_SNAPSHOT)
		take_snapshot();
	const int ret = w2182_seq_hold_flash_off(&io, r);
	/* On a failure the sequence powered the chip down. */
	chip_ok = ret == 0;
	torch = false;
	flash_verified = ret == 0;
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

bool hal_w2182_boost_safe(void) {
	return false;
}

int hal_w2182_torch(bool enable) {
	(void)enable;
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

int hal_w2182_panel_detect(struct hal_w2182_panel *p) {
	(void)p;
	return -ENODEV;
}

int hal_w2182_panel_reset_release(void) {
	return -ENODEV;
}

int hal_w2182_snapshot(const uint16_t **regs, const uint32_t **values, size_t *n, uint32_t *id) {
	*regs = NULL;
	*values = NULL;
	*n = 0;
	*id = 0;
	return -ENODEV;
}

int hal_w2182_dump(uint32_t *values, size_t n) {
	(void)values;
	(void)n;
	return -ENODEV;
}

int hal_w2182_stage(enum hal_w2182_stage stage) {
	(void)stage;
	return -ENODEV;
}

int hal_w2182_bypass(bool on) {
	(void)on;
	return -ENODEV;
}

bool hal_w2182_bypassed(void) {
	return false;
}

int hal_w2182_pins(struct hal_w2182_pins *p) {
	*p = (struct hal_w2182_pins){0};
	return -ENODEV;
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
