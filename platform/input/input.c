/* SPDX-License-Identifier: MIT */
/*
 * platform/input on hal/keypad and hal/gpio: the interrupt handlers queue key sets and slider
 * changes, input_wait() feeds them to the state machine in input_core.c and times repeats, long
 * presses and the slider's debounce (doc/hw/keypad.md facts 9 and 12-15).
 */
#include <stddef.h>

#include <board.h>
#include <hal/gpio.h>
#include <hal/keypad.h>
#include <hal/os.h>
#include <platform/input.h>

#include "input_core.h"
#ifdef FW89_SK65
#include <hal/sgold.h>
#endif

#define RAW_SCANS          16
#define SLIDER_IRQ_PRIO    2
#define NEVER              INPUT_CORE_NEVER

struct raw_scan {
	hal_keypad_keys_t keys;
	uint64_t time_us;
};

static struct input_core core;
static hal_sem_t wake;
static struct raw_scan raw[RAW_SCANS];
static volatile unsigned int raw_head, raw_tail;
static volatile uint64_t slider_due = NEVER;
static int slider_lines[HAL_EXTI_LINES];
static unsigned int slider_count;
static bool started;

/* The keys held at power-on (input_held_at_start), read once START_SCAN_US after input_init:
 * the controller has scanned the matrix by then. The keys with a start function are not
 * reported until released. */
#define START_SCAN_US 100000u
#define START_KEYS HAL_KEYPAD_KEY(FW89_KEY_STAR)
static uint64_t start_due = NEVER;
static volatile bool start_read;
static volatile hal_keypad_keys_t start_held;
static hal_keypad_keys_t start_ignored;
static hal_keypad_keys_t start_filter(hal_keypad_keys_t keys);

static void keypad_changed(const struct hal_keypad_scan *scan, void *arg) {
	(void)arg;
	unsigned int next = (raw_head + 1) % RAW_SCANS;
	struct raw_scan entry = {hal_keypad_decode(scan), hal_time_us()};

	/* Full: the newest entry takes the new state, so the last state is never lost. */
	if (next == raw_tail) {
		raw[(raw_head + RAW_SCANS - 1) % RAW_SCANS] = entry;
		return;
	}
	raw[raw_head] = entry;
	raw_head = next;
	hal_sem_post(&wake);
}

static uint32_t slider_debounce_us(void) {
	return fw89_board()->slider_debounce_ms * 1000u;
}

static uint8_t slider_read(void) {
	uint8_t levels = 0;

	for (unsigned int i = 0; i < slider_count; i++) {
		if (hal_gpio_read(input_slider_pin(i)))
			levels |= (uint8_t)(1u << i);
	}
	return levels;
}

static void slider_lines_enable(bool on) {
	for (unsigned int i = 0; i < slider_count; i++) {
		if (slider_lines[i] < 0)
			continue;
		if (on)
			hal_exti_enable((unsigned int)slider_lines[i]);
		else
			hal_exti_disable((unsigned int)slider_lines[i]);
	}
}

static void slider_changed(unsigned int line, void *arg) {
	(void)line;
	(void)arg;
	slider_lines_enable(false);
	slider_due = hal_time_us() + slider_debounce_us();
	hal_sem_post(&wake);
}

static void slider_init(void) {
	slider_count = fw89_board()->slider_gpios;
	for (unsigned int i = 0; i < slider_count; i++) {
		unsigned int pin = fw89_board()->slider_gpio[i];
		unsigned int alt = 0;
		slider_lines[i] = hal_gpio_exti_line(pin, &alt);
		if (slider_lines[i] < 0) {
			hal_log(HAL_LOG_WARN, "input: slider pin %u has no external interrupt", pin);
			continue;
		}
		hal_gpio_config(pin, HAL_GPIO_IN_ALT(alt));
		if (hal_exti_attach((unsigned int)slider_lines[i], HAL_EXTI_BOTH, SLIDER_IRQ_PRIO,
		            slider_changed, NULL) < 0) {
			hal_log(HAL_LOG_WARN, "input: slider pin %u: attach failed", pin);
			slider_lines[i] = -1;
		}
	}
}

#ifdef FW89_SK65
/* The SK65 matrix is scanned and debounced by a COP8. Drain its queued
 * transitions in order, without collapsing simultaneous key changes. */
static const struct fw89_board_key *expander_keys;
static uint8_t last_position;
static uint64_t position_due;
static uint64_t next_scan;
static bool expander_down[FW89_KEY_EXPANDER_LIMIT];

static uint8_t expander_key(uint8_t code) {
	if (code == 0x29)
		return FW89_KEY_END_CALL;
	for (unsigned i = 0; i < fw89_board()->key_count; i++) {
		const struct fw89_board_key *k = &expander_keys[i];
		unsigned row = (k->out + 2) % 8;
		unsigned col = k->in == 10 ? 9 : k->in + 1;
		if (code == row * 16 + col)
			return k->key;
	}
	return FW89_KEY_NONE;
}

static void expander_poll(uint64_t now) {
	next_scan = now + 10000;
	uint8_t levels = slider_read();
	if (levels != last_position) {
		last_position = levels;
		position_due = now + slider_debounce_us();
	} else if (position_due && now >= position_due) {
		position_due = 0;
		input_core_slider(&core, levels, now);
		hal_log(HAL_LOG_INFO, "sgold: keyboard position %u", levels);
	}
	uint8_t events[16];
	if (!hal_sk65_read(events)) {
		hal_log(HAL_LOG_WARN, "input: SK65 keypad read failed");
		next_scan = now + 100000;
		return;
	}
	for (unsigned i = 0; i < sizeof(events) && events[i]; i++) {
		uint8_t key = expander_key(events[i] & 0x7f);
		bool down = (events[i] & 0x80) != 0;
		if (!key || expander_down[key] == down)
			continue;
		expander_down[key] = down;
		if (key < 64 && (start_ignored & HAL_KEYPAD_KEY(key))) {
			if (!down)
				start_filter(start_ignored & ~HAL_KEYPAD_KEY(key));
			continue;
		}
		if (key == FW89_KEY_END_CALL && !core.end_armed) {
			if (!down) {
				core.end_armed = true;
				hal_log(HAL_LOG_INFO, "input: END released");
			}
			continue;
		}
		input_core_contact(&core, key, down, now);
	}
}
#endif

int input_init(const struct input_timing *timing) {
	static const struct input_timing defaults = {
	        INPUT_REPEAT_DELAY_MS, INPUT_REPEAT_INTERVAL_MS, INPUT_LONG_MS};

	if (started)
		return 0;
	hal_sem_init(&wake, 0);
#ifdef FW89_SK65
	if (fw89_board_is(FW89_PHONE_SK65)) {
		if (!hal_sk65_init())
			return -1;
		bool ru = hal_sk65_ru();
		expander_keys = ru ? sk65ru_keys : fw89_board()->keys;
		slider_count = fw89_board()->slider_gpios;
		last_position = slider_read();
		hal_log(HAL_LOG_INFO, "sgold: SK65 layout %s position %u", ru ? "RU" : "US",
		        last_position);
		bool held = !hal_gpio_read(fw89_board()->end_gpio);
		input_core_init(&core, timing ? timing : &defaults, held, last_position);
		if (held) {
			expander_down[FW89_KEY_END_CALL] = true;
			hal_log(HAL_LOG_INFO, "input: END held at start, ignored until released");
		}
		start_due = hal_time_us() + START_SCAN_US;
		started = true;
		return 0;
	}
#endif
	slider_init();
	slider_lines_enable(true); /* before the level is read below, as in drain() */
	bool end_held = hal_keypad_end_held();
	input_core_init(&core, timing ? timing : &defaults, end_held, slider_read());
	if (hal_keypad_init(keypad_changed, NULL) < 0) {
		hal_log(HAL_LOG_ERR, "input: keypad init failed");
		return -1;
	}
	if (end_held)
		hal_log(HAL_LOG_INFO, "input: END held at start, ignored until released");
	start_due = hal_time_us() + START_SCAN_US;
	started = true;
	return 0;
}

static uint64_t slider_deadline(void) {
	hal_irqstate_t state = hal_irq_save();
	uint64_t due = slider_due;
	hal_irq_restore(state);
	return due;
}

#ifdef FW89_S66_RAM_104
/* Check for a missed edge without assuming that a wakeup implies a key.
 * Read the controller's hardware-debounced ports twice, 20 ms apart.
 * IRQ samples queued before either read always take precedence. */
#define S66_SCAN_US 20000u
static uint64_t s66_next;
static struct hal_keypad_scan s66_last;
static bool s66_valid;

static void s66_sample(uint64_t now) {
	if (now < s66_next)
		return;
	s66_next = now + S66_SCAN_US;
	struct hal_keypad_scan scan;
	hal_irqstate_t state = hal_irq_save();
	bool empty = raw_head == raw_tail;
	hal_keypad_read(&scan);
	hal_irq_restore(state);
	if (empty && s66_valid && scan.port[0] == s66_last.port[0] &&
	        scan.port[1] == s66_last.port[1] && scan.port[2] == s66_last.port[2]) {
		hal_keypad_keys_t keys = start_filter(hal_keypad_decode(&scan));
		if (keys != core.down || !core.end_armed) {
			hal_keypad_keys_t before = core.down;
			input_core_keys(&core, keys, now);
			if (before != core.down)
				hal_log(HAL_LOG_INFO, "S66 keys recovered %08lx/%08lx/%08lx",
				        (unsigned long)scan.port[0], (unsigned long)scan.port[1],
				        (unsigned long)scan.port[2]);
		}
	}
	s66_last = scan;
	s66_valid = empty;
}
#endif

static hal_keypad_keys_t keys_now(void) {
#ifdef FW89_SK65
	if (expander_keys) {
		hal_keypad_keys_t keys = 0;
		for (unsigned int k = 0; k < FW89_KEY_EXPANDER_LIMIT && k < 64; k++)
			if (expander_down[k])
				keys |= HAL_KEYPAD_KEY(k);
		return keys;
	}
#endif
	struct hal_keypad_scan scan;
	hal_keypad_read(&scan);
	return hal_keypad_decode(&scan);
}

/* Before the start read, scans wait in the queue (with their times), so that a start key held
 * since power-on is never reported. */
static bool start_scan(uint64_t now) {
	if (start_read)
		return true;
	if (now < start_due)
		return false;
#ifdef FW89_SK65
	if (expander_keys) {
		/* The COP8 reports a held key as a press: held back until the read below. */
		start_ignored = START_KEYS;
		expander_poll(now);
	}
#endif
	start_held = keys_now();
	start_ignored = start_held & START_KEYS;
	start_read = true;
	/* END let go between input_init's read of its level and the controller's start: no scan tells. */
	hal_irqstate_t state = hal_irq_save();
	bool quiet = raw_head == raw_tail;
	hal_irq_restore(state);
	if (quiet && !core.end_armed && !(start_held & HAL_KEYPAD_KEY(fw89_board()->end_key))) {
		core.end_armed = true;
		hal_log(HAL_LOG_INFO, "input: END released");
	}
	if (start_ignored)
		hal_log(HAL_LOG_INFO, "input: * held at start, ignored until released");
	return true;
}

static hal_keypad_keys_t start_filter(hal_keypad_keys_t keys) {
	if (start_ignored & ~keys)
		hal_log(HAL_LOG_INFO, "input: * released");
	start_ignored &= keys;
	return keys & ~start_ignored;
}

static void drain(uint64_t now) {
	if (!start_scan(now))
		return;
#ifdef FW89_SK65
	if (expander_keys && now >= next_scan)
		expander_poll(now);
#endif
	for (;;) {
		hal_irqstate_t state = hal_irq_save();
		bool empty = raw_tail == raw_head;
		struct raw_scan scan = raw[raw_tail];
		hal_irq_restore(state);
		if (empty)
			break;

#ifdef FW89_S66_RAM_104
		s66_valid = false;
#endif
		bool armed = core.end_armed;
		input_core_keys(&core, start_filter(scan.keys), scan.time_us);
		if (!armed && core.end_armed)
			hal_log(HAL_LOG_INFO, "input: END released");
		raw_tail = (raw_tail + 1) % RAW_SCANS;
	}
#ifdef FW89_S66_RAM_104
	if (fw89_board_is(FW89_PHONE_S66))
		s66_sample(now);
#endif
	uint64_t due = slider_deadline();
	if (due != NEVER && now >= due) {
		hal_irqstate_t state = hal_irq_save();
		slider_due = NEVER;
		hal_irq_restore(state);
		/* Enabling drops a pending edge: read after it, so that no movement is missed. */
		slider_lines_enable(true);
		input_core_slider(&core, slider_read(), now);
	}
	input_core_tick(&core, now);
}

bool input_wait(struct input_event *ev, uint32_t timeout_ms) {
	uint64_t end = timeout_ms == INPUT_WAIT_FOREVER ? NEVER
	                                               : hal_time_us() + (uint64_t)timeout_ms * 1000u;

	for (;;) {
		uint64_t now = hal_time_us();
		drain(now);
		if (input_core_pop(&core, ev))
			return true;
		if (now >= end)
			return false;

		uint64_t due = input_core_deadline(&core);
		if (!start_read && start_due < due)
			due = start_due;
#ifdef FW89_S66_RAM_104
		if (fw89_board_is(FW89_PHONE_S66) && s66_next < due)
			due = s66_next;
#endif
#ifdef FW89_SK65
		if (expander_keys && next_scan < due)
			due = next_scan;
#endif
		uint64_t slider = slider_deadline();
		if (slider < due)
			due = slider;
		if (end < due)
			due = end;
		if (due == NEVER) {
			hal_sem_wait(&wake);
			continue;
		}
		uint64_t wait_us = due > now ? due - now : 0;
		uint64_t wait_ms = (wait_us + 999u) / 1000u;
		hal_sem_timedwait(&wake, wait_ms > UINT32_MAX - 1 ? UINT32_MAX - 1 : (uint32_t)wait_ms);
	}
}

unsigned int input_slider_count(void) {
	return fw89_board()->slider_gpios;
}

unsigned int input_slider_pin(unsigned int n) {
	return n < fw89_board()->slider_gpios ? fw89_board()->slider_gpio[n] : 0;
}

uint8_t input_slider_levels(void) {
	return slider_read();
}

bool input_held_at_start(unsigned int key) {
	if (!started || key >= 64)
		return false;
	hal_keypad_keys_t held = start_read ? start_held : keys_now();
	return (held & HAL_KEYPAD_KEY(key)) != 0;
}
