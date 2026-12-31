/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_KEY_NO_DIGIT (-1)
enum fw89_key_type {
	FW89_KEY_PRESS = 1,
	FW89_KEY_RELEASE,
	FW89_KEY_REPEAT,
	FW89_KEY_LONG_PRESS
};
#define FW89_STRUCT_V_KEY 1
struct fw89_key {
	uint8_t type;         /* enum fw89_key_type */
	uint8_t role;         /* enum fw89_key_role */
	uint8_t code;         /* enum fw89_key_code for the keys without a role */
	uint8_t repeat_count; /* for FW89_KEY_REPEAT: 1, 2, ... */
};

enum fw89_key_role {
	FW89_KEY_ROLE_NONE,
	FW89_KEY_ROLE_SOFT_LEFT,
	FW89_KEY_ROLE_SOFT_RIGHT,
	FW89_KEY_ROLE_CENTER,
	FW89_KEY_ROLE_UP,
	FW89_KEY_ROLE_DOWN,
	FW89_KEY_ROLE_LEFT,
	FW89_KEY_ROLE_RIGHT,
	FW89_KEY_ROLE_END,
	FW89_KEY_ROLE_APP_SWITCHER,
	FW89_KEY_ROLE_MUSIC,
	FW89_KEY_ROLE_PLAY_PAUSE,
	FW89_KEY_ROLE_VOLUME_UP,
	FW89_KEY_ROLE_VOLUME_DOWN,
	FW89_KEY_ROLE_SEND,
	FW89_KEY_ROLE_CAMERA,
	FW89_KEY_ROLE_COUNT
};

enum fw89_key_code {
	FW89_KEY_CODE_0 = 18,
	FW89_KEY_CODE_1,
	FW89_KEY_CODE_2,
	FW89_KEY_CODE_3,
	FW89_KEY_CODE_4,
	FW89_KEY_CODE_5,
	FW89_KEY_CODE_6,
	FW89_KEY_CODE_7,
	FW89_KEY_CODE_8,
	FW89_KEY_CODE_9,
	FW89_KEY_CODE_STAR,
	FW89_KEY_CODE_HASH
};

enum fw89_game_action {
	FW89_GAME_NONE,
	FW89_GAME_UP,
	FW89_GAME_DOWN,
	FW89_GAME_LEFT,
	FW89_GAME_RIGHT,
	FW89_GAME_FIRE,
	FW89_GAME_A,
	FW89_GAME_B,
	FW89_GAME_C,
	FW89_GAME_D
};

/* Returns 0–9 for a number key or FW89_KEY_NO_DIGIT. Check key type separately to avoid acting on
 * release or repeat. */
static inline int fw89_key_digit(const struct fw89_key *key) {
	return key->code >= FW89_KEY_CODE_0 && key->code <= FW89_KEY_CODE_9
	               ? key->code - FW89_KEY_CODE_0
	               : FW89_KEY_NO_DIGIT;
}

/* The game action of a key. */
static inline enum fw89_game_action fw89_key_game_action(const struct fw89_key *key) {
	static const enum fw89_game_action digit[10] = {FW89_GAME_NONE, FW89_GAME_A, FW89_GAME_UP,
	        FW89_GAME_B, FW89_GAME_LEFT, FW89_GAME_FIRE, FW89_GAME_RIGHT, FW89_GAME_C,
	        FW89_GAME_DOWN, FW89_GAME_D};
	switch (key->role) {
		case FW89_KEY_ROLE_UP:
			return FW89_GAME_UP;
		case FW89_KEY_ROLE_DOWN:
			return FW89_GAME_DOWN;
		case FW89_KEY_ROLE_LEFT:
			return FW89_GAME_LEFT;
		case FW89_KEY_ROLE_RIGHT:
			return FW89_GAME_RIGHT;
		case FW89_KEY_ROLE_CENTER:
			return FW89_GAME_FIRE;
		default:
			break;
	}
	int d = fw89_key_digit(key);
	return d >= 0 ? digit[d] : FW89_GAME_NONE;
}

#ifdef __cplusplus
}
#endif
