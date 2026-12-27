// SPDX-License-Identifier: MIT
/* What the board detection found (hal/board.h), for platform/board in the UI runner: nothing on
 * the host. Apart from runner.c, whose SDK headers name the key and role enums too. */
#include <stdlib.h>
#include <string.h>

#include <hal/board.h>
#include <platform/board.h>
#include <platform/input.h>

const struct hal_board_facts *hal_board_facts(void) {
	static const struct hal_board_facts none;

	return &none;
}

void __real_platform_board_device(struct platform_board_device *out);
void __wrap_platform_board_device(struct platform_board_device *out);

/* FW89_TEST_SQUARE: a C65, as no phone with a 130 x 130 screen has a card slot. FW89_TEST_SLIDER:
 * with a slider, as the SL65. */
void __wrap_platform_board_device(struct platform_board_device *out) {
	__real_platform_board_device(out);
	if (getenv("FW89_TEST_SQUARE")) {
		out->model = "C65";
		out->has_card = false;
	}
	if (getenv("FW89_TEST_SLIDER"))
		out->slider = true;
}

const char *__real_platform_board_key(unsigned int role, bool *unset);
const char *__wrap_platform_board_key(unsigned int role, bool *unset);

/* FW89_TEST_KEYS=PHONE: the keys of a phone that has other ones than the board's own
 * (test/host/boardgen/test_keys.py has all of them from their tables). */
const char *__wrap_platform_board_key(unsigned int role, bool *unset) {
	static const struct {
		const char *phone;
		const char *name[INPUT_ROLE_COUNT];
		unsigned int unset;
	} phones[] = {
	        {"e71", {[INPUT_ROLE_END] = "end", [INPUT_ROLE_VOLUME_UP] = "volume_up",
	                        [INPUT_ROLE_VOLUME_DOWN] = "volume_down"}, INPUT_ROLE_NONE},
	        {"s68", {[INPUT_ROLE_END] = "end", [INPUT_ROLE_APP_SWITCHER] = "push_to_talk",
	                        [INPUT_ROLE_PLAY_PAUSE] = "voice_memo", [INPUT_ROLE_VOLUME_UP] = "volume_up",
	                        [INPUT_ROLE_VOLUME_DOWN] = "volume_down"}, INPUT_ROLE_NONE},
	        {"s66", {[INPUT_ROLE_END] = "end", [INPUT_ROLE_APP_SWITCHER] = "browser",
	                        [INPUT_ROLE_VOLUME_UP] = "volume_up",
	                        [INPUT_ROLE_VOLUME_DOWN] = "volume_down"}, INPUT_ROLE_NONE},
	        {"c65", {[INPUT_ROLE_END] = "end", [INPUT_ROLE_APP_SWITCHER] = "browser"},
	                INPUT_ROLE_NONE},
	        {"sl65", {[INPUT_ROLE_END] = "end", [INPUT_ROLE_APP_SWITCHER] = "browser",
	                         [INPUT_ROLE_MUSIC] = "voice_memo", [INPUT_ROLE_VOLUME_UP] = "volume_up",
	                         [INPUT_ROLE_VOLUME_DOWN] = "volume_down"}, INPUT_ROLE_MUSIC},
	};
	const char *want = getenv("FW89_TEST_KEYS");

	for (unsigned int i = 0; want && i < sizeof(phones) / sizeof(phones[0]); i++) {
		if (strcmp(phones[i].phone, want))
			continue;
		*unset = role != INPUT_ROLE_NONE && role == phones[i].unset;
		return role < INPUT_ROLE_COUNT ? phones[i].name[role] : NULL;
	}
	return __real_platform_board_key(role, unset);
}
