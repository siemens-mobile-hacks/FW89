/* SPDX-License-Identifier: MIT */
/*
 * Keys as apps see them (doc/architecture.md section 6, "Input"; D20, D27).
 *
 * Apps act on roles (what a key does: softkeys, navigation, END, ...), never on key names. The
 * digit, star and hash keys have no role; apps read them by code. The values are those of
 * platform/include/platform/input.h (roles) and boardgen's enum fw89_key (codes), both append
 * only; the UI checks that they agree.
 */
#pragma once

#include <stdint.h>

enum fw89_key_type {
	FW89_KEY_PRESS = 1,
	FW89_KEY_RELEASE,
	FW89_KEY_REPEAT, /* every 150 ms after 500 ms held; not for END */
	FW89_KEY_LONG,   /* once, 700 ms after the press (doc/ui/tokens.json motion.longPressMs) */
};

enum fw89_role {
	FW89_ROLE_NONE,
	FW89_ROLE_SOFT_LEFT,
	FW89_ROLE_SOFT_RIGHT,
	FW89_ROLE_CENTER,
	FW89_ROLE_UP,
	FW89_ROLE_DOWN,
	FW89_ROLE_LEFT,
	FW89_ROLE_RIGHT,
	FW89_ROLE_END,
	FW89_ROLE_APP_SWITCHER,
	FW89_ROLE_MUSIC,
	FW89_ROLE_PLAY_PAUSE,
	FW89_ROLE_VOLUME_UP,
	FW89_ROLE_VOLUME_DOWN,
	FW89_ROLE_SEND,
	FW89_ROLE_CAMERA,
	FW89_ROLE_COUNT,
};

/* Key codes of the keys without a role. */
enum fw89_keycode {
	FW89_KC_NUM0 = 18,
	FW89_KC_NUM1,
	FW89_KC_NUM2,
	FW89_KC_NUM3,
	FW89_KC_NUM4,
	FW89_KC_NUM5,
	FW89_KC_NUM6,
	FW89_KC_NUM7,
	FW89_KC_NUM8,
	FW89_KC_NUM9,
	FW89_KC_STAR,
	FW89_KC_HASH,
};

#define FW89_STRUCT_V_KEY 1
struct fw89_key {
	uint8_t type;  /* enum fw89_key_type */
	uint8_t role;  /* enum fw89_role */
	uint8_t code;  /* the key's code (enum fw89_keycode for the keys without a role) */
	uint8_t count; /* FW89_KEY_REPEAT: 1, 2, ... */
};

/* The digit 0-9 of a key, or -1. */
static inline int fw89_key_digit(const struct fw89_key *k) {
	return k->code >= FW89_KC_NUM0 && k->code <= FW89_KC_NUM9 ? k->code - FW89_KC_NUM0 : -1;
}

/* Game actions (MIDP's, for games and J2ME later; D16): the joystick or 2, 4, 6, 8 and Centre or
   5, plus 1, 3, 7, 9 as A, B, C, D. The same keys on every phone, since roles are. */
enum fw89_game {
	FW89_GAME_NONE,
	FW89_GAME_UP,
	FW89_GAME_DOWN,
	FW89_GAME_LEFT,
	FW89_GAME_RIGHT,
	FW89_GAME_FIRE,
	FW89_GAME_A,
	FW89_GAME_B,
	FW89_GAME_C,
	FW89_GAME_D,
};

/* The game action of a key (enum fw89_game). */
static inline int fw89_key_game(const struct fw89_key *k) {
	static const unsigned char digit[10] = {FW89_GAME_NONE, FW89_GAME_A, FW89_GAME_UP, FW89_GAME_B,
	        FW89_GAME_LEFT, FW89_GAME_FIRE, FW89_GAME_RIGHT, FW89_GAME_C, FW89_GAME_DOWN,
	        FW89_GAME_D};
	switch (k->role) {
		case FW89_ROLE_UP:
			return FW89_GAME_UP;
		case FW89_ROLE_DOWN:
			return FW89_GAME_DOWN;
		case FW89_ROLE_LEFT:
			return FW89_GAME_LEFT;
		case FW89_ROLE_RIGHT:
			return FW89_GAME_RIGHT;
		case FW89_ROLE_CENTER:
			return FW89_GAME_FIRE;
		default:
			break;
	}
	int d = fw89_key_digit(k);
	return d >= 0 ? digit[d] : FW89_GAME_NONE;
}
