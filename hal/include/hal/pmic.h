/* SPDX-License-Identifier: MIT */
/*
 * The D1094 PMIC's register access (doc/hw/pmic.md). Every PMIC user (hal/light,
 * hal/pmic_audio, platform/pmic) goes through these calls: they share one lock, so a
 * read-modify-write or a register sequence is never interleaved with another user's writes.
 * Calls block on a mutex: not from interrupt context.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* I2C and the lock; reads the identification once. Safe to call more than once. */
int hal_pmic_init(void);
/* The identification register as read by hal_pmic_init (0 before it succeeded). */
uint8_t hal_pmic_id(void);

int hal_pmic_read(uint8_t reg, uint8_t *value);
int hal_pmic_write(uint8_t reg, uint8_t value);
/* reg = (reg & ~mask) | (bits & mask), read and written under the lock. */
int hal_pmic_update(uint8_t reg, uint8_t mask, uint8_t bits);
/* Writes {register, value} pairs in order, without another user's access in between. */
int hal_pmic_write_seq(const uint8_t (*regs)[2], size_t n);

/* TURNOFF_REASON (0x05): why the PMIC last switched the phone off. */
int hal_pmic_turnoff_reason(uint8_t *reason);
/* IRQ_STATUS_1 and IRQ_STATUS_2 (latched events). */
int hal_pmic_irq_status(uint8_t status[2]);
/*
 * The stock power-off request: POWER (0x0E) |= POWEROFF. On success the PMIC cuts the supplies;
 * the caller stops everything and waits.
 */
int hal_pmic_power_off(void);
