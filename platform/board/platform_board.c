/* SPDX-License-Identifier: MIT */
#include <stddef.h>

#include <board.h>
#include <hal/board.h>
#include <platform/board.h>
#include <platform/input.h>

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

const char *platform_board_key(unsigned int role, bool *unset) {
	static const uint8_t board_role[INPUT_ROLE_COUNT] = {
	        [INPUT_ROLE_END] = FW89_ROLE_END,
	        [INPUT_ROLE_APP_SWITCHER] = FW89_ROLE_APP_SWITCHER,
	        [INPUT_ROLE_MUSIC] = FW89_ROLE_MUSIC,
	        [INPUT_ROLE_PLAY_PAUSE] = FW89_ROLE_PLAY_PAUSE,
	        [INPUT_ROLE_CAMERA] = FW89_ROLE_CAMERA,
	        [INPUT_ROLE_VOLUME_UP] = FW89_ROLE_VOLUME_UP,
	        [INPUT_ROLE_VOLUME_DOWN] = FW89_ROLE_VOLUME_DOWN,
	};
	const struct fw89_board *b = fw89_board();
	unsigned int r = role < INPUT_ROLE_COUNT ? board_role[role] : 0;

	/* 0 is the left softkey's, which has no name here. */
	*unset = (b->key_unset >> r) & 1;
	return r ? b->key_name[r] : NULL;
}

size_t platform_board_detection(char *buf, size_t size) {
	return hal_board_facts_text(hal_board_facts(), buf, size);
}
