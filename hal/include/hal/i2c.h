/* SPDX-License-Identifier: MIT */
/*
 * The I2C v2 controller as a polled master (bsp lib/i2c-v2.c), shared by every user of the bus
 * (the PMIC). Calls are serialised with a mutex, so not from interrupt context.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* Pins and controller; safe to call more than once. Returns 0 or a negative errno. */
int hal_i2c_init(void);

/* addr is the 7-bit address. Return 0, -EIO on NACK or bus error, -ETIMEDOUT. */
int hal_i2c_write(uint8_t addr, const uint8_t *data, size_t n);
int hal_i2c_read(uint8_t addr, uint8_t *data, size_t n);
/* Writes reg, then reads n bytes. */
int hal_i2c_read_reg(uint8_t addr, uint8_t reg, uint8_t *data, size_t n);
int hal_i2c_write_reg(uint8_t addr, uint8_t reg, uint8_t value);
/*
 * Only from a panic with interrupts masked: no lock (its holder may be the crashed thread), an
 * interrupted transfer is aborted first. It skips the allow-list, so RAM boots write only zeros.
 */
int hal_i2c_write_reg_panic(uint8_t addr, uint8_t reg, uint8_t value);
