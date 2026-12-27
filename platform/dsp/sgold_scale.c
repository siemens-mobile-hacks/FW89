/* SPDX-License-Identifier: MIT */
/* Command 29's two words, this phone's own calibration (doc/hw/sgold-board-facts.md fact 41). */
#include <board.h>
#include <hal/os.h>

#include "../power/eelite.h"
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

int sgold_audio_scale(void) {
	static uint16_t words[2];

	if (!words[0]) {
		const struct fw89_board *b = fw89_board();
		struct eelite_block block = {0};
		uint16_t w[2];
		bool found = b->eelite && !eelite_find(SCALE_PTR(b->eelite), 0x20000, BLOCK, &block);
		bool own = choose(found ? block.data : NULL, block.size, b->audio_scale, w);

		words[1] = w[1];
		words[0] = w[0];
		hal_log(HAL_LOG_INFO, "audio: calibration %04x %04x (EELITE 42 %s %04x %04x)", w[0], w[1],
		        own ? "has" : "missing", own ? block.data[0] | block.data[1] << 8 : 0,
		        own ? block.data[2] | block.data[3] << 8 : 0);
	}
	return sgold_transfer(SGOLD_PIPE_CONFIG, (const uint16_t[]){0x29, words[0], words[1]}, 3);
}
