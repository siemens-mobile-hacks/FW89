/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

struct camera_script {
	uint8_t id;
	const uint8_t *data;
	size_t size;
};

/* One complete transaction on the camera pair, including the address phase. */
int camera_transfer(uint8_t addr, uint8_t reg, bool read, uint8_t *data, size_t size);
int camera_probe(const struct camera_script *list, const struct camera_script **found);
int camera_program(const struct camera_script *sensor);
