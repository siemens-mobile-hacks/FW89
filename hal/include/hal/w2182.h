/* SPDX-License-Identifier: MIT */
/*
 * The S75's ATI Imageon W2182 multimedia chip (doc/hw/w2182.md): its power and reset pins, the
 * MMICIF host bus, register access, and the stock's set-up of the chip's GPIO block, which holds
 * the camera flash LED's enable (W2182 GPIO3 = LED_FL_EN) at output low until a torch request.
 *
 * Every step is the stock S75 firmware's (v40 addresses in doc/hw/w2182.md); its delays are in real
 * time. Boards without a W2182 get -ENODEV from every call and nothing is touched. One user at a
 * time; the calls block for tens of milliseconds.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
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
/* GPIO3 matches the commanded steady-light state. Only the light driver changes it,
 * with the display bus reserved. */
bool hal_w2182_boost_safe(void);
int hal_w2182_torch(bool enable);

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

/*
 * The panel module's strap as the stock reads it through the chip (doc/hw/w2182.md fact 38): two
 * levels a and b of the chip's register 0x490 bit 18 with the panel port's pins driven two ways.
 * The stock's panel driver index follows from them; the SGOLD2-side strap of doc/hw/display.md
 * fact 40 is only for phones whose id read fails.
 */
enum hal_w2182_panel_type {
	HAL_W2182_PANEL_UNKNOWN = -1, /* a = 1, b = 0: the stock logs an error and takes the SSD1286 */
	HAL_W2182_PANEL_SSD1286 = 0,  /* a = 1, b = 1 */
	HAL_W2182_PANEL_LR38826A = 1, /* a = 0, b = 1 */
	HAL_W2182_PANEL_PCF8882 = 2,  /* a = 0, b = 0 */
};

struct hal_w2182_panel {
	int type;       /* enum hal_w2182_panel_type */
	unsigned int a; /* 0x490 bit 18 with 0x48C = 0x80400000 */
	unsigned int b; /* 0x490 bit 18 with 0x48C = 0x80500000 */
	uint32_t raw_a; /* the two 0x490 reads */
	uint32_t raw_b;
	uint32_t gpio_0_15; /* 0x41C read back afterwards */
};

/*
 * The stock's first set-up steps after the id (fact 37) and its chip-side panel strap (fact 38),
 * which saves the six registers it uses and puts them back; then 0x41C is read again. Returns 0
 * (p filled, flash switch verified), -EIO if GPIO3 no longer matches the commanded output (then
 * hal_w2182_flash_held_off() is false), -EBUSY in the pin bypass, -ENODEV without a chip.
 */
int hal_w2182_panel_detect(struct hal_w2182_panel *p);

/* The stock's release of the panel's reset through the chip's pin registers (fact 39). */
int hal_w2182_panel_reset_release(void);

/*
 * The stock's register writes between its strap and its first panel session, in stages
 * (doc/hw/w2182.md facts 44-49). FW89's S75 display start makes PORT, SETUP and 7C0, which the
 * pin bypass needs (fact 48); the probe payload also tries fact 20's writes one at a time. 0x41C
 * is read again afterwards, as in hal_w2182_panel_detect().
 */
enum hal_w2182_stage {
	HAL_W2182_STAGE_PORT = 1,  /* the display port's registers 0x400-0x418 */
	HAL_W2182_STAGE_SETUP = 2, /* the rest of the first session without the clock registers */
	HAL_W2182_STAGE_7C0 = 3,   /* 0x7C0 = 0x19, then 0x79 */
	HAL_W2182_STAGE_CLK28 = 4, /* fact 20's writes, one each */
	HAL_W2182_STAGE_CLK18 = 5, /* from here on register reads don't wait for the ready bit */
	HAL_W2182_STAGE_CLK24 = 6,
	HAL_W2182_STAGE_IDX5 = 7,
	HAL_W2182_STAGE_C002 = 8, /* fact 53's mode 0xC002: 0x810 |= 0x4000 */
	HAL_W2182_STAGE_830 = 9,  /* fact 53: 0x830 |= 0x00010001 */
	HAL_W2182_STAGE_ROUTE = 10, /* fact 66: the chip's I2S routing, 0x1D84-0x1DB4 */
};
int hal_w2182_stage(enum hal_w2182_stage stage);

/*
 * The pin bypass the stock writes the panel through (fact 40). on: host-bus data pins back to
 * idle and DIF_BYPASS (GPIO 87) high, CLK32 off, then the DIF pins on the DIF (ALT0), so DIF
 * cycles pass the chip to the panel; the chip's registers can't be reached until it is off again.
 * off: CLK32 on and the host bus back as at power-up (fact 6), then 0x41C re-checked as after a
 * write (its result). -ENODEV without a chip.
 */
int hal_w2182_bypass(bool on);
bool hal_w2182_bypassed(void);

/* Bring-up: the SGOLD2-side state of the chip's paths, read only (no chip access). */
struct hal_w2182_pins {
	bool powered; /* chip_ok: powered up and answering */
	bool bypassed;
	bool clk32;          /* CGU_CON2.CLK32K_EN */
	uint32_t con2;       /* CGU_CON2 */
	uint32_t clk32_pin;  /* GPIO 61 (DSPIN0, CLK32) */
	uint32_t dif_bypass; /* GPIO 87 */
	uint32_t reset;      /* GPIO 89 (DIF_RESET) */
	uint32_t mm_en;      /* GPIO 112 */
	uint32_t i2s[6];     /* I2S2 CLK0, RX, TX, WA0, CLK1, WA1 */
};
int hal_w2182_pins(struct hal_w2182_pins *p);

/*
 * Bring-up (doc/hw/w2182.md, "6. The stock's chip state"): the registers the stock's code uses by
 * number (*regs, *n of them). hal_w2182_snapshot() gives what hal_w2182_hold_flash_off() read from
 * a chip the stock left powered (the memory card boot), before its own reset and without writing
 * to the chip: 0, -ENODATA when the chip wasn't powered (RAM boot), or the read's error; *id the
 * id read. hal_w2182_dump() reads the same registers now, out of the pin bypass for the time of
 * the reads if the display had it on (then 0x41C is re-checked as after a write).
 */
int hal_w2182_snapshot(const uint16_t **regs, const uint32_t **values, size_t *n, uint32_t *id);
int hal_w2182_dump(uint32_t *values, size_t n);

/*
 * One register through the host bus. Reads wait for the chip's ready bit (-ETIMEDOUT) until 0x018
 * is written, then read as the stock does, without it (fact 49). -ENODEV before a successful
 * hal_w2182_power_up(), -EBUSY in the pin bypass.
 */
int hal_w2182_read(uint32_t reg, uint32_t *value);
int hal_w2182_write(uint32_t reg, uint32_t value);

/*
 * The stock's power-down: host-bus pins back to idle, reset pulse, MM_EN low, reset low. Call it
 * only with VBOOST off: during the reset pulse GPIO3 is back at its reset state, which lit the
 * flash LED in hardware run 6 (doc/hw/board-s75.md fact 47).
 */
void hal_w2182_power_down(void);
