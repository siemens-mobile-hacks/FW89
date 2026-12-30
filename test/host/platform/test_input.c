/* SPDX-License-Identifier: MIT */
/* platform/input's state machine (input_core.c) and names, against boardgen's board.h. */
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <platform/input.h>

#include "../lib/check.h"
#include <hal/keypad.h>
#include <platform/input_core.h>

#define MS(x)  ((uint64_t)(x) * 1000u)
#define KEY(k) HAL_KEYPAD_KEY(k)

static const struct input_timing timing = {
        INPUT_REPEAT_DELAY_MS, INPUT_REPEAT_INTERVAL_MS, INPUT_LONG_MS};

static void expect(struct input_core *c, uint8_t type, unsigned int key, uint64_t t,
        unsigned int value, int line) {
	struct input_event ev;

	if (!input_core_pop(c, &ev)) {
		fprintf(stderr, "%s:%d: no event, expected %s %s\n", __FILE__, line, input_type_name(type),
		        input_key_name(key));
		failures++;
		return;
	}
	if (ev.type != type || ev.key != key || ev.time_us != t || ev.value != value) {
		fprintf(stderr, "%s:%d: got %s %s t=%llu v=%u, expected %s %s t=%llu v=%u\n", __FILE__,
		        line, input_type_name(ev.type), input_key_name(ev.key),
		        (unsigned long long)ev.time_us, ev.value, input_type_name(type),
		        input_key_name(key), (unsigned long long)t, value);
		failures++;
	}
	CHECK_INT(ev.role, type == INPUT_SLIDER ? INPUT_ROLE_NONE : input_core_role(key));
}

#define EXPECT(c, type, key, t, value) expect(c, type, key, t, value, __LINE__)

static void expect_none(struct input_core *c, int line) {
	struct input_event ev;

	if (input_core_pop(c, &ev)) {
		fprintf(stderr, "%s:%d: unexpected %s %s\n", __FILE__, line, input_type_name(ev.type),
		        input_key_name(ev.key));
		failures++;
	}
}

#define EXPECT_NONE(c) expect_none(c, __LINE__)

static void test_press_release(void) {
	struct input_core c;

	input_core_init(&c, &timing, false, 0);
	input_core_keys(&c, KEY(FW89_KEY_NUM1), MS(10));
	input_core_keys(&c, KEY(FW89_KEY_NUM1) | KEY(fw89_board()->role[FW89_ROLE_UP]), MS(20));
	input_core_keys(&c, KEY(fw89_board()->role[FW89_ROLE_UP]), MS(30));
	input_core_keys(&c, 0, MS(40));
	EXPECT(&c, INPUT_PRESS, FW89_KEY_NUM1, MS(10), 0);
	EXPECT(&c, INPUT_PRESS, fw89_board()->role[FW89_ROLE_UP], MS(20), 0);
	EXPECT(&c, INPUT_RELEASE, FW89_KEY_NUM1, MS(30), 0);
	EXPECT(&c, INPUT_RELEASE, fw89_board()->role[FW89_ROLE_UP], MS(40), 0);
	EXPECT_NONE(&c);
	CHECK(input_core_deadline(&c) == INPUT_CORE_NEVER);

	input_core_keys(&c, KEY(fw89_board()->role[FW89_ROLE_UP]), MS(50));
	input_core_keys(&c, KEY(fw89_board()->role[FW89_ROLE_UP]), MS(60));
	EXPECT(&c, INPUT_PRESS, fw89_board()->role[FW89_ROLE_UP], MS(50), 0);
	EXPECT_NONE(&c);
}

static void test_end_held_at_start(void) {
	struct input_core c;
	const hal_keypad_keys_t end = KEY(fw89_board()->end_key);

	input_core_init(&c, &timing, true, 0);
	CHECK(!c.end_armed);
	input_core_keys(&c, end, MS(100));
	input_core_tick(&c, MS(3000));
	CHECK(input_core_deadline(&c) == INPUT_CORE_NEVER);
	input_core_keys(&c, end | KEY(FW89_KEY_NUM5), MS(3100));
	input_core_keys(&c, end, MS(3200));
	EXPECT(&c, INPUT_PRESS, FW89_KEY_NUM5, MS(3100), 0);
	EXPECT(&c, INPUT_RELEASE, FW89_KEY_NUM5, MS(3200), 0);
	EXPECT_NONE(&c);

	input_core_keys(&c, 0, MS(5000));
	CHECK(c.end_armed);
	EXPECT_NONE(&c);
	input_core_keys(&c, end, MS(6000));
	input_core_keys(&c, 0, MS(6100));
	EXPECT(&c, INPUT_PRESS, fw89_board()->end_key, MS(6000), 0);
	EXPECT(&c, INPUT_RELEASE, fw89_board()->end_key, MS(6100), 0);
	EXPECT_NONE(&c);

	/* Not held at start: END counts from the first scan. */
	input_core_init(&c, &timing, false, 0);
	input_core_keys(&c, end, MS(100));
	EXPECT(&c, INPUT_PRESS, fw89_board()->end_key, MS(100), 0);
}

static void test_repeat_and_long(void) {
	struct input_core c;
	const unsigned int k = fw89_board()->role[FW89_ROLE_DOWN];

	input_core_init(&c, &timing, false, 0);
	input_core_keys(&c, KEY(k), MS(1000));
	EXPECT(&c, INPUT_PRESS, k, MS(1000), 0);
	CHECK(input_core_deadline(&c) == MS(1500));
	input_core_tick(&c, MS(1499));
	EXPECT_NONE(&c);
	input_core_tick(&c, MS(1500));
	EXPECT(&c, INPUT_REPEAT, k, MS(1500), 1);
	CHECK(input_core_deadline(&c) == MS(1650));
	/* A late tick catches up, in time order, with the times the events were due. */
	input_core_tick(&c, MS(1960));
	EXPECT(&c, INPUT_REPEAT, k, MS(1650), 2);
	EXPECT(&c, INPUT_LONG, k, MS(1700), 0);
	EXPECT(&c, INPUT_REPEAT, k, MS(1800), 3);
	EXPECT(&c, INPUT_REPEAT, k, MS(1950), 4);
	EXPECT_NONE(&c);
	CHECK(input_core_deadline(&c) == MS(2100));
	input_core_keys(&c, 0, MS(2000));
	EXPECT(&c, INPUT_RELEASE, k, MS(2000), 0);
	CHECK(input_core_deadline(&c) == INPUT_CORE_NEVER);
	input_core_tick(&c, MS(5000));
	EXPECT_NONE(&c);
}

static void test_stalled_reader(void) {
	struct input_core c;
	const unsigned int k = fw89_board()->role[FW89_ROLE_DOWN];
	input_core_init(&c, &timing, false, 0);
	input_core_keys(&c, KEY(k), MS(1000));
	input_core_tick(&c, MS(6000));
	EXPECT(&c, INPUT_PRESS, k, MS(1000), 0);
	EXPECT(&c, INPUT_REPEAT, k, MS(1500), 1);
	EXPECT(&c, INPUT_LONG, k, MS(1700), 0);
	EXPECT_NONE(&c);
	CHECK(input_core_deadline(&c) == MS(6150));
	input_core_keys(&c, 0, MS(6010));
	EXPECT(&c, INPUT_RELEASE, k, MS(6010), 0);
}

static void test_end_long_no_repeat(void) {
	struct input_core c;
	const unsigned int end = fw89_board()->end_key;

	input_core_init(&c, &timing, false, 0);
	input_core_keys(&c, KEY(end), 0);
	CHECK(input_core_deadline(&c) == MS(INPUT_LONG_MS));
	input_core_tick(&c, MS(3000));
	EXPECT(&c, INPUT_PRESS, end, 0, 0);
	EXPECT(&c, INPUT_LONG, end, MS(INPUT_LONG_MS), 0);
	EXPECT_NONE(&c);
	CHECK(input_core_deadline(&c) == INPUT_CORE_NEVER);
}

static void test_repeat_count_saturates(void) {
	struct input_core c;
	struct input_event ev;
	unsigned int last = 0;

	input_core_init(&c, &timing, false, 0);
	input_core_keys(&c, KEY(FW89_KEY_NUM0), 0);
	input_core_pop(&c, &ev);
	for (unsigned int i = 0; i < 300; i++) {
		input_core_tick(&c, MS(INPUT_REPEAT_DELAY_MS) + MS(INPUT_REPEAT_INTERVAL_MS) * i);
		while (input_core_pop(&c, &ev)) {
			if (ev.type == INPUT_REPEAT)
				last = ev.value;
		}
	}
	CHECK_INT(last, 255);
}

static void test_many_keys(void) {
	struct input_core c;
	hal_keypad_keys_t keys = 0;
	unsigned int presses = 0;
	struct input_event ev;

	input_core_init(&c, &timing, false, 0);
	for (unsigned int k = FW89_KEY_NUM0; k <= FW89_KEY_NUM9; k++)
		keys |= KEY(k);
	input_core_keys(&c, keys, 0);
	while (input_core_pop(&c, &ev))
		presses += ev.type == INPUT_PRESS;
	CHECK_INT(presses, 10);
	/* Keys past the held slots are reported but don't repeat. */
	input_core_tick(&c, MS(INPUT_REPEAT_DELAY_MS));
	unsigned int repeats = 0;
	while (input_core_pop(&c, &ev))
		repeats += ev.type == INPUT_REPEAT;
	CHECK_INT(repeats, INPUT_CORE_HELD);
	input_core_keys(&c, 0, MS(600));
	unsigned int releases = 0;
	while (input_core_pop(&c, &ev))
		releases += ev.type == INPUT_RELEASE;
	CHECK_INT(releases, 10);
	/* Freed slots are reused. */
	input_core_keys(&c, KEY(FW89_KEY_STAR), MS(700));
	CHECK(input_core_deadline(&c) == MS(1200));
}

static void test_overflow(void) {
	struct input_core c;

	input_core_init(&c, &timing, false, 0);
	for (unsigned int i = 0; i < INPUT_CORE_EVENTS; i++)
		input_core_keys(&c, i % 2 ? 0 : KEY(FW89_KEY_NUM1), MS(i));
	CHECK_INT(c.dropped, 0);
	input_core_keys(&c, 0, MS(100));
	input_core_keys(&c, KEY(FW89_KEY_NUM2), MS(101));
	CHECK_INT(c.dropped, 1);
	EXPECT(&c, INPUT_PRESS, FW89_KEY_NUM1, 0, 0);
}

static void test_slider(void) {
	struct input_core c;

	input_core_init(&c, &timing, false, 0x2);
	input_core_slider(&c, 0x2, MS(1));
	EXPECT_NONE(&c);
	input_core_slider(&c, 0x0, MS(2));
	input_core_slider(&c, 0x3, MS(3));
	EXPECT(&c, INPUT_SLIDER, FW89_KEY_NONE, MS(2), 0x0);
	EXPECT(&c, INPUT_SLIDER, FW89_KEY_NONE, MS(3), 0x3);
	EXPECT_NONE(&c);
	/* doc/hw/keypad.md facts 15 and 21; doc/hw/sl65-slider.md fact 7. */
	CHECK_INT(input_slider_position(0x0), INPUT_SLIDER_UNKNOWN);
	CHECK_INT(input_slider_position(0x1), INPUT_SLIDER_OPEN);
	CHECK_INT(input_slider_position(0x2), INPUT_SLIDER_CLOSED);
	CHECK_INT(input_slider_position(0x3), INPUT_SLIDER_BETWEEN);
}

static void test_roles_and_names(void) {
	const unsigned int role_keys[INPUT_ROLE_COUNT] = {
	        [INPUT_ROLE_SOFT_LEFT] = fw89_board()->role[FW89_ROLE_SOFT_LEFT],
	        [INPUT_ROLE_SOFT_RIGHT] = fw89_board()->role[FW89_ROLE_SOFT_RIGHT],
	        [INPUT_ROLE_CENTER] = fw89_board()->role[FW89_ROLE_CENTER],
	        [INPUT_ROLE_UP] = fw89_board()->role[FW89_ROLE_UP],
	        [INPUT_ROLE_DOWN] = fw89_board()->role[FW89_ROLE_DOWN],
	        [INPUT_ROLE_LEFT] = fw89_board()->role[FW89_ROLE_LEFT],
	        [INPUT_ROLE_RIGHT] = fw89_board()->role[FW89_ROLE_RIGHT],
	        [INPUT_ROLE_END] = fw89_board()->role[FW89_ROLE_END],
	        [INPUT_ROLE_APP_SWITCHER] = fw89_board()->role[FW89_ROLE_APP_SWITCHER],
	        [INPUT_ROLE_MUSIC] = fw89_board()->role[FW89_ROLE_MUSIC],
	        [INPUT_ROLE_PLAY_PAUSE] = fw89_board()->role[FW89_ROLE_PLAY_PAUSE],
	        [INPUT_ROLE_VOLUME_UP] = fw89_board()->role[FW89_ROLE_VOLUME_UP],
	        [INPUT_ROLE_VOLUME_DOWN] = fw89_board()->role[FW89_ROLE_VOLUME_DOWN],
	        [INPUT_ROLE_SEND] = fw89_board()->role[FW89_ROLE_SEND],
	        [INPUT_ROLE_CAMERA] = fw89_board()->role[FW89_ROLE_CAMERA],
	};

	for (unsigned int r = 1; r < INPUT_ROLE_COUNT; r++) {
		if (role_keys[r] != FW89_KEY_NONE)
			CHECK_INT(input_core_role(role_keys[r]), r);
		CHECK(strcmp(input_role_name(r), "?") != 0 && strcmp(input_role_name(r), "-") != 0);
	}
	CHECK_INT(input_core_role(FW89_KEY_NUM1), INPUT_ROLE_NONE);
	CHECK_INT(input_core_role(FW89_KEY_NONE), INPUT_ROLE_NONE);
	CHECK_INT(input_core_role(fw89_board()->end_key), INPUT_ROLE_END);

	for (unsigned int k = 1; k < FW89_KEY_COUNT; k++)
		CHECK(strcmp(input_key_name(k), "?") != 0);
	CHECK_STR(input_key_name(FW89_KEY_NAV_UP), "NAV_UP");
	CHECK_STR(input_key_name(FW89_KEY_HASH), "HASH");
	CHECK_STR(input_key_name(FW89_KEY_COUNT), "?");
	CHECK_STR(input_role_name(INPUT_ROLE_APP_SWITCHER), "app_switcher");
	CHECK_STR(input_role_name(INPUT_ROLE_COUNT), "?");
	CHECK_STR(input_type_name(INPUT_LONG), "long");
	CHECK_STR(input_type_name(0), "?");
	CHECK_STR(input_type_name(99), "?");
}

int main(void) {
	test_press_release();
	test_end_held_at_start();
	test_repeat_and_long();
	test_stalled_reader();
	test_end_long_no_repeat();
	test_repeat_count_saturates();
	test_many_keys();
	test_overflow();
	test_slider();
	test_roles_and_names();
	if (failures)
		fprintf(stderr, "%d checks failed\n", failures);
	return failures ? 1 : 0;
}
