/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One complete transaction on the camera pair, including the address phase (hal/src/i2c). */
int camera_transfer(uint8_t addr, uint8_t reg, bool read, uint8_t *data, size_t size);
