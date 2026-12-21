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

/* Owned by powerd. A failed write leaves the motor state unknown. */
bool power_vibra_init(void);
int power_vibra_drive(unsigned strength);
