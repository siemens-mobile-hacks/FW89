/* SPDX-License-Identifier: MIT */
/*
 * The stock S75's W2182 sequences (doc/hw/w2182.md; v40 addresses there): power-up with the
 * CLK32 clock and MMICIF set-up (A02AE9EC), the host-bus pin switch (A02AEDC0), the id read
 * (A02AF36C), the GPIO block set-up (A038B3B8), register access (A03F18EC, A03F195C) and power-down
 * (A02AEF98, A02AED38).
 */
#include <errno.h>
#include <stddef.h>

#include <hal/w2182.h>

#include "w2182-internal.h"

/* SGOLD2 GPIO_PIN values: manual output low, the host-bus functions, the idle inputs. */
#define CFG_OUT_LOW   0x0500u
#define CFG_BUS_DATA  0x0033u /* in and out ALT2 */
#define CFG_BUS_CTRL  0x0030u /* out ALT2 */
#define CFG_BUS_WAIT  0xA003u /* WAITB: in ALT2, pull-up */
#define CFG_MM_INT0   0x0002u
#define CFG_MM_INT1   0x0003u
#define CFG_IDLE      0xC100u
#define CFG_IDLE_DIF0 0xA100u

/* Stock pin tables A0436704 (power), A04366BC (bus control), A043653C/A04365FC (bus data). */
static const uint8_t power_pins[] = {
        W2182_PIN_RESET, W2182_PIN_MM_EN, W2182_PIN_BYPASS, W2182_PIN_CIF_PD};
static const uint8_t ctrl_pins[] = {25, 26, 96, 97, 98};            /* DIF_CD, CS1, CS2, WR, RD */
#define PIN_WAIT 86                                                 /* CIF_PCLK = WAITB */
static const uint8_t data_pins[] = {78, 79, 80, 81, 82, 83, 84, 85, /* CIF_D0-7 = DQ0-7 */
        24, 30, 23, 91, 92, 93, 94, 95};                            /* DIF_D0-7 = DQ8-15 */
#define PIN_DIF_D0 24

const struct w2182_reg_value w2182_gpio_setup[8] = {
        {0x41C, 0x02080000},
        {0x420, 0x00060000},
        {0x424, 0x000013F7},
        {0x42C, 0x00000008},
        {0x428, 0x003C0000},
        {0x830, 0x00010000},
        {0x834, 0x0000FF02},
        {0x838, 0x003C0000},
};

static void mmicif_update(const struct w2182_io *io, uint32_t off, uint32_t clear, uint32_t set) {
	io->mmicif_write(off, (io->mmicif_read(off) & ~clear) | set);
}

static void mmicif_setup(const struct w2182_io *io) {
	io->mmicif_write(
	        W2182_MMICIF_CLC, (io->mmicif_read(W2182_MMICIF_CLC) & 0xFF0000C2u) | 0x10100u);
	mmicif_update(io, W2182_MMICIF_CONFIG, 0x3u, 0x1u);
	io->mmicif_write(W2182_MMICIF_2C, 0x02000000u);
	mmicif_update(io, W2182_MMICIF_44, 0x3D0u, 0x40u);
	io->mmicif_write(W2182_MMICIF_48, 0x0400090Au);
	io->mmicif_write(W2182_MMICIF_4C, 0);
	io->mmicif_write(W2182_MMICIF_50, 0x1F1F1F00u);
	io->mmicif_write(W2182_MMICIF_54, 0x09000200u);
	io->mmicif_write(W2182_MMICIF_IRQSC, 0xFFu);
	io->mmicif_write(W2182_MMICIF_IRQSM, 0xFFu);
	io->mmicif_write(W2182_MMICIF_80, 0);
	mmicif_update(io, W2182_MMICIF_44, 0x3C0u, 0x140u);
}

static int bus_wait_ready(const struct w2182_io *io, uint32_t status) {
	const uint64_t start = io->time_us();

	while (!(io->bus_read16(status) & W2182_BUS_READY)) {
		if (io->time_us() - start > W2182_BUS_TIMEOUT_US)
			return -ETIMEDOUT;
	}
	return 0;
}

static int bus_read(const struct w2182_io *io, uint32_t status, uint32_t reg, uint32_t *value) {
	io->bus_write16(status, 0);
	io->bus_write32(W2182_BUS_DATA, W2182_BUS_REG_CMD + reg);
	const int ret = bus_wait_ready(io, status);
	*value = ret < 0 ? 0 : io->bus_read32(W2182_BUS_DATA);
	return ret;
}

int w2182_seq_power_up(const struct w2182_io *io, uint32_t *id) {
	for (size_t i = 0; i < sizeof(power_pins); i++)
		io->pin_config(power_pins[i], CFG_OUT_LOW);
	io->clk32(true);
	mmicif_setup(io);
	io->pin_write(W2182_PIN_RESET, false);
	io->pin_write(W2182_PIN_MM_EN, true);
	io->pin_write(W2182_PIN_BYPASS, false);
	io->sleep_ms(W2182_FRAMES_MS(4));
	io->pin_write(W2182_PIN_RESET, true);
	io->sleep_ms(W2182_FRAMES_MS(4));

	io->pin_config(W2182_PIN_MM_INT0, CFG_MM_INT0);
	io->pin_config(W2182_PIN_MM_INT1, CFG_MM_INT1);
	for (size_t i = 0; i < sizeof(ctrl_pins); i++)
		io->pin_config(ctrl_pins[i], CFG_BUS_CTRL);
	io->pin_config(PIN_WAIT, CFG_BUS_WAIT);
	io->pin_write(W2182_PIN_BYPASS, false);
	io->sleep_ms(W2182_FRAMES_MS(4));
	for (size_t i = 0; i < sizeof(data_pins); i++)
		io->pin_config(data_pins[i], CFG_BUS_DATA);

	uint32_t value;
	int ret = bus_read(io, W2182_BUS_STATUS_FW, 0, &value);
	if (id)
		*id = value;
	if (ret < 0)
		return ret;
	if (value != HAL_W2182_CHIP_ID)
		return -ENODEV;
	mmicif_update(io, W2182_MMICIF_44, 0, 0x18u);
	return 0;
}

int w2182_seq_read(const struct w2182_io *io, uint32_t reg, uint32_t *value) {
	return bus_read(io, W2182_BUS_STATUS_ATI, reg, value);
}

void w2182_seq_write(const struct w2182_io *io, uint32_t reg, uint32_t value) {
	io->bus_write16(W2182_BUS_STATUS_ATI, 0);
	io->bus_write32(W2182_BUS_DATA, W2182_BUS_REG_CMD + reg);
	io->bus_write32(W2182_BUS_DATA, value);
}

int w2182_seq_gpio_safe(const struct w2182_io *io, uint32_t *gpio_0_15, uint32_t *gpio_16_31) {
	uint32_t lo, hi;

	for (size_t i = 0; i < sizeof(w2182_gpio_setup) / sizeof(w2182_gpio_setup[0]); i++)
		w2182_seq_write(io, w2182_gpio_setup[i].reg, w2182_gpio_setup[i].value);
	int ret = w2182_seq_read(io, HAL_W2182_REG_GPIO_0_15, &lo);
	if (ret == 0)
		ret = w2182_seq_read(io, HAL_W2182_REG_GPIO_16_31, &hi);
	else
		hi = 0;
	if (gpio_0_15)
		*gpio_0_15 = lo;
	if (gpio_16_31)
		*gpio_16_31 = hi;
	if (ret < 0)
		return ret;
	return (lo & (HAL_W2182_GPIO3_OE | HAL_W2182_GPIO3_LEVEL)) == HAL_W2182_GPIO3_OE ? 0 : -EIO;
}

void w2182_seq_power_down(const struct w2182_io *io) {
	for (size_t i = 0; i < sizeof(data_pins); i++)
		io->pin_config(data_pins[i], data_pins[i] == PIN_DIF_D0 ? CFG_IDLE_DIF0 : CFG_IDLE);
	io->pin_write(W2182_PIN_BYPASS, true);

	io->pin_write(W2182_PIN_RESET, false);
	io->sleep_ms(W2182_FRAMES_MS(3));
	io->pin_write(W2182_PIN_RESET, true);
	io->sleep_ms(W2182_FRAMES_MS(3));
	io->pin_write(W2182_PIN_MM_EN, false);
	io->sleep_ms(W2182_FRAMES_MS(3));
	io->pin_write(W2182_PIN_RESET, false);
	io->clk32(false);
}

int w2182_seq_hold_flash_off(const struct w2182_io *io, struct hal_w2182_report *r) {
	r->gpio = -ENODEV;
	r->gpio_0_15 = 0;
	r->gpio_16_31 = 0;
	r->power_up = w2182_seq_power_up(io, &r->id);
	if (r->power_up == 0)
		r->gpio = w2182_seq_gpio_safe(io, &r->gpio_0_15, &r->gpio_16_31);
	if (r->gpio < 0) {
		w2182_seq_power_down(io);
		return r->power_up < 0 ? r->power_up : r->gpio;
	}
	return 0;
}

bool w2182_write_allowed(uint32_t reg, uint32_t value) {
	for (size_t i = 0; i < sizeof(w2182_gpio_setup) / sizeof(w2182_gpio_setup[0]); i++) {
		if (w2182_gpio_setup[i].reg == reg && w2182_gpio_setup[i].value == value)
			return true;
	}
	return false;
}
