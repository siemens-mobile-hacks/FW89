/* SPDX-License-Identifier: MIT */
#include <stddef.h>
#include <string.h>

#include <board.h>

#include <hal/keypad.h>
#include <platform/input_core.h>

#define MS(x) ((uint64_t)(x) * 1000u)

/* The board's role for each input role: an index of fw89_board()->role. */
static const uint8_t board_role[INPUT_ROLE_COUNT] = {
        [INPUT_ROLE_SOFT_LEFT] = FW89_ROLE_SOFT_LEFT,
        [INPUT_ROLE_SOFT_RIGHT] = FW89_ROLE_SOFT_RIGHT,
        [INPUT_ROLE_CENTER] = FW89_ROLE_CENTER,
        [INPUT_ROLE_UP] = FW89_ROLE_UP,
        [INPUT_ROLE_DOWN] = FW89_ROLE_DOWN,
        [INPUT_ROLE_LEFT] = FW89_ROLE_LEFT,
        [INPUT_ROLE_RIGHT] = FW89_ROLE_RIGHT,
        [INPUT_ROLE_END] = FW89_ROLE_END,
        [INPUT_ROLE_APP_SWITCHER] = FW89_ROLE_APP_SWITCHER,
        [INPUT_ROLE_MUSIC] = FW89_ROLE_MUSIC,
        [INPUT_ROLE_PLAY_PAUSE] = FW89_ROLE_PLAY_PAUSE,
        [INPUT_ROLE_VOLUME_UP] = FW89_ROLE_VOLUME_UP,
        [INPUT_ROLE_VOLUME_DOWN] = FW89_ROLE_VOLUME_DOWN,
        [INPUT_ROLE_SEND] = FW89_ROLE_SEND,
        [INPUT_ROLE_CAMERA] = FW89_ROLE_CAMERA,
};

uint8_t input_core_role(unsigned int key) {
	if (key == FW89_KEY_NONE)
		return INPUT_ROLE_NONE;
	for (unsigned int r = 1; r < INPUT_ROLE_COUNT; r++) {
		if (fw89_board()->role[board_role[r]] == key)
			return (uint8_t)r;
	}
	return INPUT_ROLE_NONE;
}

static void push(struct input_core *c, uint8_t type, uint8_t key, uint8_t value, uint64_t t) {
	if (c->count == INPUT_CORE_EVENTS) {
		c->dropped++;
		return;
	}
	struct input_event *ev = &c->queue[(c->head + c->count) % INPUT_CORE_EVENTS];
	ev->time_us = t;
	ev->type = type;
	ev->key = key;
	ev->role = type == INPUT_SLIDER ? INPUT_ROLE_NONE : input_core_role(key);
	ev->value = value;
	c->count++;
}

bool input_core_pop(struct input_core *c, struct input_event *ev) {
	if (c->count == 0)
		return false;
	*ev = c->queue[c->head];
	c->head = (c->head + 1) % INPUT_CORE_EVENTS;
	c->count--;
	return true;
}

void input_core_init(
        struct input_core *c, const struct input_timing *t, bool end_held, uint8_t slider) {
	memset(c, 0, sizeof(*c));
	c->timing = *t;
	c->end_armed = !end_held;
	c->slider = slider;
	for (unsigned int i = 0; i < INPUT_CORE_HELD; i++)
		c->held[i].key = FW89_KEY_NONE;
}

static struct input_held *find_held(struct input_core *c, unsigned int key) {
	for (unsigned int i = 0; i < INPUT_CORE_HELD; i++) {
		if (c->held[i].key == key)
			return &c->held[i];
	}
	return NULL;
}

void input_core_contact(struct input_core *c, uint8_t k, bool down, uint64_t now_us) {
	if (!down) {
		struct input_held *h = find_held(c, k);
		if (h)
			h->key = FW89_KEY_NONE;
		push(c, INPUT_RELEASE, (uint8_t)k, 0, now_us);
	} else {
		struct input_held *h = find_held(c, FW89_KEY_NONE);
		if (h) {
			h->key = (uint8_t)k;
			h->repeats = 0;
			h->long_sent = false;
			h->press_us = now_us;
			h->next_repeat_us = k == fw89_board()->end_key ? INPUT_CORE_NEVER
			                                            : now_us + MS(c->timing.repeat_delay_ms);
		}
		push(c, INPUT_PRESS, (uint8_t)k, 0, now_us);
	}
}

void input_core_keys(struct input_core *c, hal_keypad_keys_t keys, uint64_t now_us) {
	const hal_keypad_keys_t end = HAL_KEYPAD_KEY(fw89_board()->end_key);

	if (!c->end_armed) {
		if (keys & end)
			keys &= ~end;
		else
			c->end_armed = true;
	}

	hal_keypad_keys_t released = c->down & ~keys;
	hal_keypad_keys_t pressed = keys & ~c->down;
	c->down = keys;

	for (unsigned int k = 1; k < FW89_KEY_COUNT; k++) {
		if (!(released & HAL_KEYPAD_KEY(k)))
			continue;
		input_core_contact(c, k, false, now_us);
	}
	for (unsigned int k = 1; k < FW89_KEY_COUNT; k++) {
		if (!(pressed & HAL_KEYPAD_KEY(k)))
			continue;
		input_core_contact(c, k, true, now_us);
	}
}

static uint64_t long_due(const struct input_core *c, const struct input_held *h) {
	return h->long_sent ? INPUT_CORE_NEVER : h->press_us + MS(c->timing.long_ms);
}

static uint64_t held_due(const struct input_core *c, const struct input_held *h) {
	uint64_t l = long_due(c, h);
	return l < h->next_repeat_us ? l : h->next_repeat_us;
}

uint64_t input_core_deadline(const struct input_core *c) {
	uint64_t best = INPUT_CORE_NEVER;

	for (unsigned int i = 0; i < INPUT_CORE_HELD; i++) {
		const struct input_held *h = &c->held[i];
		if (h->key != FW89_KEY_NONE && held_due(c, h) < best)
			best = held_due(c, h);
	}
	return best;
}

void input_core_tick(struct input_core *c, uint64_t now_us) {
	for (;;) {
		struct input_held *next = NULL;
		uint64_t due = INPUT_CORE_NEVER;

		for (unsigned int i = 0; i < INPUT_CORE_HELD; i++) {
			struct input_held *h = &c->held[i];
			if (h->key != FW89_KEY_NONE && held_due(c, h) < due) {
				due = held_due(c, h);
				next = h;
			}
		}
		if (!next || due > now_us)
			return;
		if (due == long_due(c, next)) {
			next->long_sent = true;
			push(c, INPUT_LONG, next->key, 0, due);
		} else {
			if (next->repeats < UINT8_MAX)
				next->repeats++;
			/* Catch up short scheduling delays, but never flood the queue
			 * after a stalled reader or crowd out long presses and releases. */
			uint64_t interval = MS(c->timing.repeat_interval_ms);
			next->next_repeat_us = now_us - due >= 3 * interval ? now_us + interval : due + interval;
			push(c, INPUT_REPEAT, next->key, next->repeats, due);
		}
	}
}

void input_core_slider(struct input_core *c, uint8_t levels, uint64_t now_us) {
	if (levels == c->slider)
		return;
	c->slider = levels;
	push(c, INPUT_SLIDER, FW89_KEY_NONE, levels, now_us);
}
