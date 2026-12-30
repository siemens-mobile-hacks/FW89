/* SPDX-License-Identifier: MIT */
/* Byte commands shared by the Epson L2F50333T and PD161971A panels. */
#pragma once

#include <hal/dif.h>

static inline int epson_cmd(uint8_t c, const uint8_t *params, size_t n) {
	int ret = hal_dif_write_cmd(&c, 1);

	return ret < 0 || n == 0 ? ret : hal_dif_write_data(params, n);
}

static inline int epson_cmd1(uint8_t c, uint8_t param) {
	return epson_cmd(c, &param, 1);
}

/* 32 red levels 0, 2 ... 60, 63; 64 green levels 0-63; blue as red.
 * See doc/hw/board-s68.md fact 8 and doc/hw/display.md fact 79. */
static inline int epson_rgbset(void) {
	uint8_t t[128];

	for (unsigned int i = 0; i < 32; i++) {
		t[i] = (uint8_t)(i == 31 ? 0x3F : i * 2);
		t[96 + i] = t[i];
	}
	for (unsigned int i = 0; i < 64; i++)
		t[32 + i] = (uint8_t)i;
	return epson_cmd(0x2D, t, sizeof(t));
}
