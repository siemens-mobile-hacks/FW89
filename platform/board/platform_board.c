/* SPDX-License-Identifier: MIT */
#include <stddef.h>

#include <board.h>
#include <hal/board.h>
#include <platform/board.h>

const char *platform_board_name(void) {
	return fw89_board()->name;
}

const char *platform_board_image(void) {
	return FW89_IMAGE_ID;
}

void platform_board_device(struct platform_board_device *out) {
	const struct fw89_board *b = fw89_board();

	out->model = b->model;
	out->chip = FW89_BOARD_CPU_NAME;
	out->hardware_id = b->hardware_id;
	out->slider = b->slider_gpios != 0;
	out->has_card = b->has_card;
}

size_t platform_board_detection(char *buf, size_t size) {
	return hal_board_facts_text(hal_board_facts(), buf, size);
}
