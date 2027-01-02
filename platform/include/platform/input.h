/* SPDX-License-Identifier: MIT */
/*
 * Key and slider events (doc/architecture.md section 6, "Input"). OS-agnostic: an OS layer runs
 * input_wait() in one thread and hands the events on (on NuttX: /dev/keys, os/nuttx/boards).
 *
 * Key codes are boardgen's enum fw89_key, the same on every board; roles are FW89's (D20). END
 * is ignored from power-on until it has been released once. Every key repeats while held except
 * END; every key, END included, also reports one long press.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum input_type {
	INPUT_PRESS = 1,
	INPUT_RELEASE,
	INPUT_REPEAT,
	INPUT_LONG,
	INPUT_SLIDER,
};

/* What a key does in FW89 (boards/<board>.toml [keys]); append only. */
enum input_role {
	INPUT_ROLE_NONE,
	INPUT_ROLE_SOFT_LEFT,
	INPUT_ROLE_SOFT_RIGHT,
	INPUT_ROLE_CENTER,
	INPUT_ROLE_UP,
	INPUT_ROLE_DOWN,
	INPUT_ROLE_LEFT,
	INPUT_ROLE_RIGHT,
	INPUT_ROLE_END,
	INPUT_ROLE_APP_SWITCHER,
	INPUT_ROLE_MUSIC,
	INPUT_ROLE_PLAY_PAUSE,
	INPUT_ROLE_VOLUME_UP,
	INPUT_ROLE_VOLUME_DOWN,
	INPUT_ROLE_SEND,
	INPUT_ROLE_CAMERA,
	INPUT_ROLE_COUNT,
};

struct input_event {
	uint64_t time_us; /* hal_time_us() of the scan, or when a repeat or long press was due */
	uint8_t type;     /* enum input_type */
	uint8_t key;      /* enum fw89_key; 0 for INPUT_SLIDER */
	uint8_t role;     /* enum input_role */
	uint8_t value;    /* REPEAT: count from 1 (stops at 255); SLIDER: switch levels, bit n =
	                     input_slider_pin(n) high */
};

struct input_timing {
	uint32_t repeat_delay_ms;
	uint32_t repeat_interval_ms;
	uint32_t long_ms;
};

/* Defaults; long_ms is doc/ui/tokens.json motion.longPressMs. */
#define INPUT_REPEAT_DELAY_MS    500
#define INPUT_REPEAT_INTERVAL_MS 150
#define INPUT_LONG_MS            700

/* Starts the keypad and the slider; timing NULL for the defaults. Returns 0 or negative. */
int input_init(const struct input_timing *timing);
/* Waits up to timeout_ms for the next event. One consumer only. */
/* INPUT_WAIT_FOREVER: no timeout; the thread wakes only for the keys' interrupts and the
   deadlines of a key held down (repeats, long press). */
#define INPUT_WAIT_FOREVER UINT32_MAX
bool input_wait(struct input_event *ev, uint32_t timeout_ms);

/* The slider's position switches (none on phones without one). */
unsigned int input_slider_count(void);
unsigned int input_slider_pin(unsigned int n);
uint8_t input_slider_levels(void);
/* The position these levels (an INPUT_SLIDER event's value) mean, as the stocks take them
 * (doc/hw/keypad.md fact 21): each switch is low at its end of the travel, the first closed, the
 * second open. Both low is no position. */
enum input_slider {
	INPUT_SLIDER_UNKNOWN,
	INPUT_SLIDER_OPEN,
	INPUT_SLIDER_CLOSED,
	INPUT_SLIDER_BETWEEN,
};
enum input_slider input_slider_position(uint8_t levels);
/* Whether the key (enum fw89_key) was held at power-on: read once, 100 ms after input_init(),
 * and kept for the whole boot. * held then is not reported as a key until released. */
bool input_held_at_start(unsigned int key);

/* "NAV_UP", "soft_left", "press"; "?" for an unknown value. */
unsigned input_key_limit(void);
const char *input_key_name(unsigned int key);
const char *input_role_name(unsigned int role);
const char *input_type_name(unsigned int type);

uint8_t input_core_role(unsigned int key);

/* The SK65's letter keyboard. */
enum {
	INPUT_LETTER_SHIFT = 1,
	INPUT_LETTER_ALT,
	INPUT_LETTER_SYMBOL,
	INPUT_LETTER_BACKSPACE = '\b',
	INPUT_LETTER_ENTER = '\n',
};
bool input_has_letters(void);
/* A key code's Latin character ('a'-'z' , . ? - and the space) or one of the above; 0 for any other
 * key. */
int input_letter(unsigned int key);
/* The keycaps, which the phone can't tell: with the Russian ones some letters have other contacts
 * (doc/hw/sgold-sk65.md fact 5). */
bool input_letters_ru(void);
void input_letters_set_ru(bool ru);
