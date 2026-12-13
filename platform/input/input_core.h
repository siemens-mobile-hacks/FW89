/* SPDX-License-Identifier: MIT */
/*
 * The input state machine without hardware or OS: key sets and slider levels go in with their
 * time, events come out. input.c feeds it; test/host/platform/ tests it.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <hal/keypad.h>
#include <platform/input.h>

#define INPUT_CORE_HELD   8
#define INPUT_CORE_EVENTS 32
#define INPUT_CORE_NEVER  UINT64_MAX

struct input_held {
	uint8_t key;
	uint8_t repeats;
	bool long_sent;
	uint64_t press_us;
	uint64_t next_repeat_us;
};

struct input_core {
	struct input_timing timing;
	hal_keypad_keys_t down;
	bool end_armed;
	uint8_t slider;
	struct input_held held[INPUT_CORE_HELD];
	struct input_event queue[INPUT_CORE_EVENTS];
	unsigned int head, count;
	uint32_t dropped;
};

/* end_held: END was down at power-on and stays ignored until released. */
void input_core_init(
        struct input_core *c, const struct input_timing *t, bool end_held, uint8_t slider);
/* The keys pressed now: press and release events for the difference. */
/* A single debounced transition from an event-based keypad. */
void input_core_contact(struct input_core *c, uint8_t key, bool down, uint64_t now_us);
void input_core_keys(struct input_core *c, hal_keypad_keys_t keys, uint64_t now_us);
/* Repeat and long press events due by now_us. */
void input_core_tick(struct input_core *c, uint64_t now_us);
/* When input_core_tick has something to do next, or INPUT_CORE_NEVER. */
uint64_t input_core_deadline(const struct input_core *c);
void input_core_slider(struct input_core *c, uint8_t levels, uint64_t now_us);
bool input_core_pop(struct input_core *c, struct input_event *ev);
uint8_t input_core_role(unsigned int key);
