/* SPDX-License-Identifier: MIT */
/*
 * The S75's ATI Imageon W2182 multimedia chip (doc/hw/w2182.md): its power and reset pins, the
 * MMICIF host bus, register access, and the stock's set-up of the chip's GPIO block, which holds
 * the camera flash LED's enable (W2182 GPIO3 = LED_FL_EN) at output low.
 *
 * Every step is the stock S75 firmware's (v40 addresses in doc/hw/w2182.md); its delays are in real
 * time. Boards without a W2182 get -ENODEV from every call and nothing is touched. One user at a
 * time; the calls block for tens of milliseconds.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Register 0, read by the stock right after power-up; any other value means no usable chip. */
#define HAL_W2182_CHIP_ID 0x574B1002u

/* GPIO block (doc/hw/w2182.md, "GPIO block"): [31:16] output enable, [15:0] output level. */
#define HAL_W2182_REG_GPIO_0_15  0x41Cu
#define HAL_W2182_REG_GPIO_16_31 0x420u
/* LED_FL_EN: output enable and level bits of GPIO3 in HAL_W2182_REG_GPIO_0_15. */
#define HAL_W2182_GPIO3_OE    (1u << 19)
#define HAL_W2182_GPIO3_LEVEL (1u << 3)

/*
 * Powers the chip (MM_EN), releases its reset (DIF_RESET), sets up the MMICIF and switches the
 * host-bus pins to it, then reads the chip id. Returns 0 if the id is HAL_W2182_CHIP_ID,
 * -ENODEV if not (the chip stays powered: call hal_w2182_power_down()), -ETIMEDOUT if the chip
 * never answered. *id gets what was read (0 on a time-out); id may be NULL.
 */
int hal_w2182_power_up(uint32_t *id);

/*
 * The stock's GPIO block set-up: GPIO3 (LED_FL_EN), GPIO9, GPIO17 (LED_FL_TRIG) and GPIO18
 * (EXT_FL_TRIG) output low, then a read-back. Returns 0 only if the read-back shows GPIO3 as an
 * output driven low; -EIO if not, -ENODEV before a successful hal_w2182_power_up(). gpio_0_15 and
 * gpio_16_31 get the read-back values (may be NULL).
 */
int hal_w2182_gpio_safe(uint32_t *gpio_0_15, uint32_t *gpio_16_31);

/* True after hal_w2182_gpio_safe() returned 0 and until hal_w2182_power_down(). */
bool hal_w2182_flash_held_off(void);

struct hal_w2182_report {
	int power_up;        /* hal_w2182_power_up()'s result */
	int gpio;            /* hal_w2182_gpio_safe()'s, -ENODEV if it wasn't reached */
	uint32_t id;         /* the chip id read (0 on a time-out) */
	uint32_t gpio_0_15;  /* the GPIO read-back, 0 if it wasn't reached */
	uint32_t gpio_16_31; /* (registers 0x41C and 0x420) */
};

/*
 * The gate before the backlight boost (D46): hal_w2182_power_up(), then hal_w2182_gpio_safe();
 * on any failure hal_w2182_power_down(), so the chip is either set up with GPIO3 read back as an
 * output driven low or unpowered. Returns 0 (hal_w2182_flash_held_off() is then true) or the
 * first failure. r may be NULL.
 */
int hal_w2182_hold_flash_off(struct hal_w2182_report *r);

/* One register through the host bus. -ENODEV before a successful hal_w2182_power_up(). */
int hal_w2182_read(uint32_t reg, uint32_t *value);
int hal_w2182_write(uint32_t reg, uint32_t value);

/*
 * The stock's power-down: host-bus pins back to idle, reset pulse, MM_EN low, reset low. Call it
 * only with VBOOST off: during the reset pulse GPIO3 is back at its reset state, which lit the
 * flash LED in hardware run 6 (doc/hw/board-s75.md fact 47).
 */
void hal_w2182_power_down(void);
