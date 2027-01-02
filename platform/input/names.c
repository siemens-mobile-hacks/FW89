/* SPDX-License-Identifier: MIT */
#include <board.h>
#include <platform/input.h>

/* boardgen's KEY_NAMES (tools/boardgen/overlay.py); a new key code needs its name here. */
_Static_assert(FW89_KEY_COUNT == 30, "add the new key codes' names");

static const char *const key_names[FW89_KEY_COUNT] = {
        [FW89_KEY_NONE] = "-",
        [FW89_KEY_NAV_UP] = "NAV_UP",
        [FW89_KEY_NAV_DOWN] = "NAV_DOWN",
        [FW89_KEY_NAV_LEFT] = "NAV_LEFT",
        [FW89_KEY_NAV_RIGHT] = "NAV_RIGHT",
        [FW89_KEY_NAV_CENTER] = "NAV_CENTER",
        [FW89_KEY_SOFT_LEFT] = "SOFT_LEFT",
        [FW89_KEY_SOFT_RIGHT] = "SOFT_RIGHT",
        [FW89_KEY_SEND] = "SEND",
        [FW89_KEY_END_CALL] = "END_CALL",
        [FW89_KEY_CLEAR] = "CLEAR",
        [FW89_KEY_MUSIC] = "MUSIC",
        [FW89_KEY_PLAY_PAUSE] = "PLAY_PAUSE",
        [FW89_KEY_PTT] = "PTT",
        [FW89_KEY_CAMERA] = "CAMERA",
        [FW89_KEY_BROWSER] = "BROWSER",
        [FW89_KEY_VOLUME_UP] = "VOLUME_UP",
        [FW89_KEY_VOLUME_DOWN] = "VOLUME_DOWN",
        [FW89_KEY_NUM0] = "NUM0",
        [FW89_KEY_NUM1] = "NUM1",
        [FW89_KEY_NUM2] = "NUM2",
        [FW89_KEY_NUM3] = "NUM3",
        [FW89_KEY_NUM4] = "NUM4",
        [FW89_KEY_NUM5] = "NUM5",
        [FW89_KEY_NUM6] = "NUM6",
        [FW89_KEY_NUM7] = "NUM7",
        [FW89_KEY_NUM8] = "NUM8",
        [FW89_KEY_NUM9] = "NUM9",
        [FW89_KEY_STAR] = "STAR",
        [FW89_KEY_HASH] = "HASH",
};

static const char *const role_names[INPUT_ROLE_COUNT] = {
        [INPUT_ROLE_NONE] = "-",
        [INPUT_ROLE_SOFT_LEFT] = "soft_left",
        [INPUT_ROLE_SOFT_RIGHT] = "soft_right",
        [INPUT_ROLE_CENTER] = "center",
        [INPUT_ROLE_UP] = "up",
        [INPUT_ROLE_DOWN] = "down",
        [INPUT_ROLE_LEFT] = "left",
        [INPUT_ROLE_RIGHT] = "right",
        [INPUT_ROLE_END] = "end",
        [INPUT_ROLE_APP_SWITCHER] = "app_switcher",
        [INPUT_ROLE_MUSIC] = "music",
        [INPUT_ROLE_PLAY_PAUSE] = "play_pause",
        [INPUT_ROLE_VOLUME_UP] = "volume_up",
        [INPUT_ROLE_VOLUME_DOWN] = "volume_down",
        [INPUT_ROLE_SEND] = "send",
        [INPUT_ROLE_CAMERA] = "camera",
};

static const char *const type_names[] = {
        [INPUT_PRESS] = "press",
        [INPUT_RELEASE] = "release",
        [INPUT_REPEAT] = "repeat",
        [INPUT_LONG] = "long",
        [INPUT_SLIDER] = "slider",
};

const char *input_key_name(unsigned int key) {
#ifdef FW89_SK65
	if (key >= FW89_KEY_COUNT && key < FW89_KEY_EXPANDER_LIMIT)
		return fw89_expander_names[key - FW89_KEY_COUNT];
#endif
	return key < FW89_KEY_COUNT && key_names[key] ? key_names[key] : "?";
}

const char *input_role_name(unsigned int role) {
	return role < INPUT_ROLE_COUNT ? role_names[role] : "?";
}

enum input_slider input_slider_position(uint8_t levels) {
	return (enum input_slider)(levels & 3);
}

const char *input_type_name(unsigned int type) {
	return type < sizeof(type_names) / sizeof(type_names[0]) && type_names[type] ? type_names[type]
	                                                                             : "?";
}

int input_letter(unsigned int key) {
#ifdef FW89_SK65
	switch (key) {
		case FW89_KEY_QWERTY_SHIFT_LEFT:
		case FW89_KEY_QWERTY_SHIFT_RIGHT:
			return INPUT_LETTER_SHIFT;
		case FW89_KEY_QWERTY_ALT:
			return INPUT_LETTER_ALT;
		case FW89_KEY_QWERTY_BLUE:
			return INPUT_LETTER_SYMBOL;
		case FW89_KEY_QWERTY_BACKSPACE:
			return INPUT_LETTER_BACKSPACE;
		case FW89_KEY_QWERTY_ENTER:
			return INPUT_LETTER_ENTER;
		case FW89_KEY_QWERTY_SPACE:
		case FW89_KEY_QWERTY_SPACE_LEFT:
			return ' ';
		case FW89_KEY_QWERTY_COMMA:
			return ',';
		case FW89_KEY_QWERTY_DOT:
			return '.';
		case FW89_KEY_QWERTY_QUESTION:
			return '?';
		case FW89_KEY_QWERTY_MINUS:
			return '-';
		default:
			if (key >= FW89_KEY_COUNT && key < FW89_KEY_EXPANDER_LIMIT) {
				const char *name = fw89_expander_names[key - FW89_KEY_COUNT] + sizeof("QWERTY_") - 1;
				if (name[0] >= 'A' && name[0] <= 'Z' && !name[1])
					return name[0] - 'A' + 'a';
			}
			return 0;
	}
#else
	(void)key;
	return 0;
#endif
}

unsigned input_key_limit(void) {
#ifdef FW89_SK65
	const struct fw89_board *b = fw89_board();
	for (unsigned i = 0; i < b->key_count; i++)
		if (b->keys[i].key >= FW89_KEY_COUNT)
			return FW89_KEY_EXPANDER_LIMIT;
#endif
	return FW89_KEY_COUNT;
}
