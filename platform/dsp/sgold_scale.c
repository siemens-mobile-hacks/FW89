/* SPDX-License-Identifier: MIT */
/* Command 29's two words, this phone's own calibration (doc/hw/sgold-board-facts.md fact 41). */
#include <errno.h>
#include <string.h>

#include <board.h>
#include <hal/os.h>

#include "../power/eelite.h"
#include "../power/eeprom_region.h"
#include "sgold_internal.h"

#ifndef SCALE_PTR
#define SCALE_PTR(addr) ((const uint8_t *)(uintptr_t)(addr))
#endif

#define BLOCK 0x42

/* As the stock's audio_routing_get_volume (S66 A1021F68): each word on its own, or the script's default. */
static bool choose(const uint8_t *data, size_t size, const uint16_t limits[4], uint16_t words[2]) {
	bool own = data && size >= 4;

	for (unsigned int i = 0; i < 2; i++) {
		uint16_t v = own ? (uint16_t)(data[2 * i] | data[2 * i + 1] << 8) : 0;

		words[i] = own && v >= limits[2 * i] && v <= limits[2 * i + 1] ? v : 0x2000;
	}
	return own;
}

/* The block's first four bytes and its size. */
static int read_calibration(uint32_t eelite, uint8_t data[4], uint32_t *size) {
	struct eelite_block block;
	const bool held = eeprom_hold();
	int ret = eelite_find(SCALE_PTR(eelite), SGOLD_EELITE_BYTES, BLOCK, &block);

	if (ret == 0) {
		*size = block.size;
		memcpy(data, block.data, block.size < 4 ? block.size : 4);
	}
	return eeprom_release(held, ret);
}

int sgold_audio_scale(void) {
	static uint16_t words[2];
	static bool known;

	if (!known) {
		const struct fw89_board *b = fw89_board();
		uint8_t data[4] = {0};
		uint32_t size = 0;
		int ret = b->eelite ? read_calibration(b->eelite, data, &size) : -ENOENT;
		bool own = choose(ret == 0 ? data : NULL, size, b->audio_scale, words);

		known = ret != -EAGAIN;
		hal_log(HAL_LOG_INFO, "audio: calibration %04x %04x (EELITE 42 %s %04x %04x)", words[0],
		        words[1], own ? "has" : "missing", data[0] | data[1] << 8, data[2] | data[3] << 8);
	}
	return sgold_transfer(SGOLD_PIPE_CONFIG, (const uint16_t[]){0x29, words[0], words[1]}, 3);
}
