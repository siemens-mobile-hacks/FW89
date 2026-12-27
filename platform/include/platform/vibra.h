/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct vibra_curve {
	uint16_t low, step;
	uint8_t n, level[5];
};

struct vibra_cal {
	uint8_t n;
	struct vibra_curve curves[10];
};

bool vibra_parse(struct vibra_cal *cal, const uint8_t *data, uint32_t size);
int vibra_code(const struct vibra_cal *cal, unsigned strength, int mv, int dk);

/* Owned by powerd. */
bool power_vibra_init(void);
/* The drive, 0..84, for each of n strengths at the battery's voltage and temperature, read now.
   Returns the highest or a negative errno. */
unsigned power_vibra_least(void); /* a strength below it doesn't turn the motor */
int power_vibra_codes(const uint8_t *strength, uint8_t *code, unsigned n);
/* A failed write leaves the motor's state unknown. */
bool power_vibra_write(unsigned code);
