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

#include <platform/input_core.h>
#ifdef FW89_SK65
#include <hal/capcom_edge.h>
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

#ifdef FW89_SK65
static const struct fw89_board_key *expander_keys;
static const struct hal_capcom_line sk65_slider_lines[] = {{0, 0}, {1, 0}}; /* P3, P5 */
#endif

static void slider_lines_enable(bool on) {
#ifdef FW89_SK65
	if (expander_keys) {
		for (unsigned int i = 0; i < 2; i++)
			hal_capcom_edge(sk65_slider_lines[i], on ? HAL_EXTI_BOTH : HAL_EXTI_OFF);
		return;
	}
#endif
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
 * transitions in order, without collapsing simultaneous key changes.
 * Its line's falling edge asks for the read (doc/hw/sgold-sk65.md facts 8 and 9). */
#define EXPANDER_AGAIN_US  10000u
#define EXPANDER_FAILED_US 100000u
static int expander_line;
static volatile uint64_t expander_due = NEVER;
static bool expander_down[FW89_KEY_EXPANDER_LIMIT];
/* A missed edge would leave the keypad silent for good: until EDGES_TRUSTED have come in a row, the
 * line's level is looked at too. */
#define WATCH_US      30000u
#define EDGES_TRUSTED 3u
static volatile unsigned int expander_edges;
static uint64_t watch_due;

static bool watching(void) {
	return expander_keys && expander_edges < EDGES_TRUSTED;
}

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

static void expander_asks(unsigned int line, void *arg) {
	(void)arg;
	hal_exti_disable(line);
	if (expander_edges < EDGES_TRUSTED)
		expander_edges++;
	expander_due = hal_time_us();
	hal_sem_post(&wake);
}

static void switch_changed(int irq, void *arg) {
	(void)irq;
	slider_changed(0, arg);
}

static uint64_t expander_deadline(void) {
	hal_irqstate_t state = hal_irq_save();
	uint64_t due = expander_due;
	hal_irq_restore(state);
	return due;
}

static void expander_again(uint64_t due) {
	hal_irqstate_t state = hal_irq_save();
	if (due < expander_due)
		expander_due = due;
	hal_irq_restore(state);
}

static bool expander_init(void) {
	unsigned int pin = 7, alt = 0;

	expander_line = hal_gpio_exti_line(pin, &alt);
	if (expander_line < 0 || hal_exti_attach((unsigned int)expander_line, HAL_EXTI_FALLING, SLIDER_IRQ_PRIO,
	                                 expander_asks, NULL) < 0)
		return false;
	for (unsigned int i = 0; i < 2; i++)
		if (hal_capcom_edge_attach(sk65_slider_lines[i], switch_changed, NULL) < 0)
			return false;
	return true;
}

static void expander_read(uint64_t now) {
	hal_irqstate_t state = hal_irq_save();
	expander_due = NEVER;
	hal_irq_restore(state);
	/* Enabling drops a pending edge: the line's level is read after it. */
	hal_exti_enable((unsigned int)expander_line);
	uint8_t events[16];
	if (!hal_sk65_read(events)) {
		hal_log(HAL_LOG_WARN, "input: SK65 keypad read failed");
		expander_again(now + EXPANDER_FAILED_US);
		return;
	}
	if (events[0])
		expander_again(now + EXPANDER_AGAIN_US);
	else if (!hal_gpio_read(7))
		expander_edges = 0; /* low without an event: no edge can come */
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

static void expander_watch(uint64_t now) {
	static bool said;
	if (!watching() || now < watch_due)
		return;
	watch_due = now + WATCH_US;
	if (hal_gpio_read(7) || expander_deadline() != NEVER)
		return;
	if (!said)
		hal_log(HAL_LOG_WARN, "input: SK65 keypad line low without its edge");
	said = true;
	expander_edges = 0;
	expander_read(now);
}
#endif

bool input_has_letters(void) {
#ifdef FW89_SK65
	return fw89_board_is(FW89_PHONE_SK65);
#else
	return false;
#endif
}

bool input_letters_ru(void) {
#ifdef FW89_SK65
	return expander_keys == sk65ru_keys;
#else
	return false;
#endif
}

void input_letters_set_ru(bool ru) {
#ifdef FW89_SK65
	if (input_has_letters())
		expander_keys = ru ? sk65ru_keys : fw89_board()->keys;
#else
	(void)ru;
#endif
}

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
		if (!expander_init()) {
			hal_log(HAL_LOG_ERR, "input: SK65 interrupts failed");
			return -1;
		}
		slider_lines_enable(true);
		uint8_t levels = slider_read();
		hal_log(HAL_LOG_INFO, "sgold: SK65 layout %s position %u", ru ? "RU" : "US", levels);
		bool held = !hal_gpio_read(fw89_board()->end_gpio);
		input_core_init(&core, timing ? timing : &defaults, held, levels);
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
		expander_read(now);
		expander_edges = 0;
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
	if (expander_keys && now >= expander_deadline())
		expander_read(now);
	if (expander_keys)
		expander_watch(now);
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
		uint8_t levels = slider_read();
		input_core_slider(&core, levels, now);
#ifdef FW89_SK65
		if (expander_keys)
			hal_log(HAL_LOG_INFO, "sgold: keyboard position %u", levels);
#endif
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
		if (expander_keys && start_read && expander_deadline() < due)
			due = expander_deadline();
		if (watching() && start_read && watch_due < due)
			due = watch_due;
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
