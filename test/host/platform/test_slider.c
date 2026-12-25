/* SPDX-License-Identifier: MIT */
/*
 * platform/input's slider on simulated GPIOs and external interrupts: a movement right at the end
 * of the debounce, or of the start, still ends in the slider's real position.
 */
#include <stdarg.h>
#include <string.h>

#include <board.h>
#include <hal/gpio.h>
#include <hal/keypad.h>
#include <hal/os.h>
#include <platform/input.h>

#include "../lib/check.h"

static uint64_t now = 1000000;
static bool level, enabled, pending;
static hal_exti_handler_t handler;
static hal_keypad_handler_t keypad;
static hal_keypad_keys_t keys;
static int flip_after_read = -1; /* reads until the level changes just behind one */
static bool flip_in_enable;      /* the level changes as the lines are being enabled */

static void edge(void) {
	level = !level;
	if (enabled && handler)
		handler(0, NULL);
	else
		pending = true;
}

bool hal_gpio_read(unsigned int pin) {
	bool v = level;

	(void)pin;
	if (flip_after_read >= 0 && flip_after_read-- == 0)
		edge();
	return v;
}
void hal_gpio_config(unsigned int pin, uint32_t config) {
	(void)pin;
	(void)config;
}
int hal_gpio_exti_line(unsigned int pin, unsigned int *alt) {
	(void)pin;
	*alt = 0;
	return 0;
}
int hal_exti_attach(
        unsigned int line, enum hal_exti_edge e, int prio, hal_exti_handler_t fn, void *arg) {
	(void)line;
	(void)e;
	(void)prio;
	(void)arg;
	handler = fn;
	return 0;
}
/* As the HAL's: a request pending from before is dropped. */
void hal_exti_enable(unsigned int line) {
	(void)line;
	if (flip_in_enable) {
		flip_in_enable = false;
		edge();
	}
	pending = false;
	enabled = true;
}
void hal_exti_disable(unsigned int line) {
	(void)line;
	enabled = false;
}

int hal_keypad_init(hal_keypad_handler_t fn, void *arg) {
	(void)arg;
	keypad = fn;
	return 0;
}
void hal_keypad_read(struct hal_keypad_scan *scan) {
	memset(scan, 0, sizeof(*scan));
}
hal_keypad_keys_t hal_keypad_decode(const struct hal_keypad_scan *scan) {
	(void)scan;
	return keys;
}
bool hal_keypad_end_held(void) {
	return true; /* and let go right behind this read */
}

hal_irqstate_t hal_irq_save(void) {
	return 0;
}
void hal_irq_restore(hal_irqstate_t s) {
	(void)s;
}
uint64_t hal_time_us(void) {
	return now;
}
void hal_sem_init(hal_sem_t *s, unsigned int v) {
	(void)s;
	(void)v;
}
void hal_sem_post(hal_sem_t *s) {
	(void)s;
}
void hal_sem_wait(hal_sem_t *s) {
	(void)s;
	now += 1000;
}
bool hal_sem_timedwait(hal_sem_t *s, uint32_t ms) {
	(void)s;
	now += (ms ? ms : 1) * 1000u;
	return false;
}
void hal_log(enum hal_log_level l, const char *fmt, ...) {
	(void)l;
	(void)fmt;
}

/* The slider events of the next second; the last one's levels in *last. */
static unsigned events(int *last) {
	struct input_event ev;
	unsigned n = 0;

	for (uint64_t end = now + 1000000; now < end;)
		if (input_wait(&ev, 50)) {
			*last = ev.value;
			n++;
		}
	return n;
}

int main(void) {
	int first = -1, last = -1;

	CHECK(fw89_board()->slider_gpios > 0);
	/* A movement between the start's read and its enable. */
	flip_after_read = 0;
	CHECK_INT(input_init(NULL), 0);
	CHECK_INT(events(&first), 1);
	/* A plain movement back. */
	edge();
	CHECK_INT(events(&last), 1);
	CHECK(last != first);
	/* Out, and back just behind the read at the end of the debounce: both are reported. */
	flip_after_read = 0;
	edge();
	CHECK_INT(events(&last), 2);
	CHECK(last != first);
	/* The same as the lines are being enabled: back where it was, nothing to report. */
	flip_in_enable = true;
	edge();
	CHECK_INT(events(&last), 0);
	edge();
	CHECK_INT(events(&last), 1);
	CHECK_INT(last, first);
	/* END's release at the start raised no scan: the next press counts all the same. */
	struct hal_keypad_scan scan = {0};
	keys = HAL_KEYPAD_KEY(fw89_board()->end_key);
	keypad(&scan, NULL);
	struct input_event ev;
	CHECK(input_wait(&ev, 0));
	CHECK_INT(ev.type, INPUT_PRESS);
	CHECK_INT(ev.key, fw89_board()->end_key);
	return check_result("test_slider");
}
