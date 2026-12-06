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

#define RAW_SCANS          16
#define SLIDER_DEBOUNCE_US 97000u /* fact 15: 21 ticks of 4.615 ms */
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
	slider_due = hal_time_us() + SLIDER_DEBOUNCE_US;
	hal_sem_post(&wake);
}

static void slider_init(void) {
#if FW89_BOARD_HAS_SLIDER
	slider_count = FW89_BOARD_SLIDER_GPIOS;
	for (unsigned int i = 0; i < slider_count; i++) {
		unsigned int pin = fw89_board_slider_gpio[i];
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
#endif
}

int input_init(const struct input_timing *timing) {
	static const struct input_timing defaults = {
	        INPUT_REPEAT_DELAY_MS, INPUT_REPEAT_INTERVAL_MS, INPUT_LONG_MS};

	if (started)
		return 0;
	hal_sem_init(&wake, 0);
	slider_init();
	bool end_held = hal_keypad_end_held();
	input_core_init(&core, timing ? timing : &defaults, end_held, slider_read());
	if (hal_keypad_init(keypad_changed, NULL) < 0) {
		hal_log(HAL_LOG_ERR, "input: keypad init failed");
		return -1;
	}
	slider_lines_enable(true);
	if (end_held)
		hal_log(HAL_LOG_INFO, "input: END held at start, ignored until released");
	started = true;
	return 0;
}

static uint64_t slider_deadline(void) {
	hal_irqstate_t state = hal_irq_save();
	uint64_t due = slider_due;
	hal_irq_restore(state);
	return due;
}

static void drain(uint64_t now) {
	for (;;) {
		hal_irqstate_t state = hal_irq_save();
		bool empty = raw_tail == raw_head;
		struct raw_scan scan = raw[raw_tail];
		hal_irq_restore(state);
		if (empty)
			break;

		bool armed = core.end_armed;
		input_core_keys(&core, scan.keys, scan.time_us);
		raw_tail = (raw_tail + 1) % RAW_SCANS;
		if (!armed && core.end_armed)
			hal_log(HAL_LOG_INFO, "input: END released, accepted from now on");
	}
	uint64_t due = slider_deadline();
	if (due != NEVER && now >= due) {
		hal_irqstate_t state = hal_irq_save();
		slider_due = NEVER;
		hal_irq_restore(state);
		input_core_slider(&core, slider_read(), now);
		slider_lines_enable(true);
	}
	input_core_tick(&core, now);
}

bool input_wait(struct input_event *ev, uint32_t timeout_ms) {
	uint64_t end = hal_time_us() + (uint64_t)timeout_ms * 1000u;

	for (;;) {
		uint64_t now = hal_time_us();
		drain(now);
		if (input_core_pop(&core, ev))
			return true;
		if (now >= end)
			return false;

		uint64_t due = input_core_deadline(&core);
		uint64_t slider = slider_deadline();
		if (slider < due)
			due = slider;
		if (end < due)
			due = end;
		uint64_t wait_us = due > now ? due - now : 0;
		hal_sem_timedwait(&wake, (uint32_t)((wait_us + 999u) / 1000u));
	}
}

unsigned int input_slider_count(void) {
	return FW89_BOARD_SLIDER_GPIOS;
}

unsigned int input_slider_pin(unsigned int n) {
#if FW89_BOARD_HAS_SLIDER
	if (n < FW89_BOARD_SLIDER_GPIOS)
		return fw89_board_slider_gpio[n];
#endif
	(void)n;
	return 0;
}

uint8_t input_slider_levels(void) {
	return slider_read();
}
