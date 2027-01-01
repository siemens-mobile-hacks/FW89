/* SPDX-License-Identifier: MIT */
/* platform/accessory/accessory_sgold.c against the SGOLD stocks' codes and pins (doc/hw/sgold-accessory.md;
 * tools/re/stock_accessory.py reads the same from each stock). */
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/capcom_edge.h>
#include <hal/gpio.h>
#include <hal/usart.h>
#include <platform/accessory.h>

#define UART_PINS 0xFFFFu /* the UART's own configuration */

static int failures;
static uint32_t config[HAL_GPIO_PINS];
static const char *plugged = "0111"; /* AC_RX, AC_CTS, AC_RTS, AC_DCD: '0', '1' or 'T' (as AC_TX) */
static bool uart = true, tx = true;
static hal_irq_handler_t edge_handler;
static enum hal_exti_edge edges[2][8];
static void (*timer_fn)(void *);
static void *timer_arg;
static bool asleep; /* an edge is lost */
static uint32_t timer_ms, now_ms, tx_low_at, tx_low_ms;
static unsigned tx_lows;

#define CHECK(cond, ...)                                   \
	do {                                                   \
		if (!(cond)) {                                     \
			fprintf(stderr, "%s:%d: ", __FILE__, __LINE__); \
			fprintf(stderr, __VA_ARGS__);                  \
			fputc('\n', stderr);                           \
			failures++;                                    \
		}                                                  \
	} while (0)

static bool level(unsigned int pin) {
	static const uint8_t pins[4] = {
	        FW89_GPIO_AC_RX, FW89_GPIO_AC_CTS, FW89_GPIO_AC_RTS, FW89_GPIO_AC_DCD};

	if (pin == FW89_GPIO_AC_TX)
		return tx;
	for (int i = 0; i < 4; i++)
		if (pins[i] == pin)
			return plugged[i] == 'T' ? tx : plugged[i] == '1';
	return false;
}

bool hal_gpio_read(unsigned int pin) {
	return level(pin);
}

void hal_gpio_config(unsigned int pin, uint32_t value) {
	CHECK(pin >= FW89_GPIO_AC_RX && pin <= FW89_GPIO_AC_DCD, "pin %u written", pin);
	if (pin == FW89_GPIO_AC_TX) {
		bool high = value & HAL_GPIO_HIGH;
		if (tx && !high) {
			tx_low_at = now_ms;
			tx_lows++;
		} else if (!tx && high) {
			tx_low_ms = now_ms - tx_low_at;
		}
		tx = high;
	}
	config[pin] = value;
}

void hal_usart0_connect(bool on) {
	uart = on;
	if (on) {
		tx = true;
		config[FW89_GPIO_AC_TX] = config[FW89_GPIO_AC_RX] = UART_PINS;
	}
}

int hal_capcom_edge_attach(struct hal_capcom_line l, hal_irq_handler_t handler, void *arg) {
	(void)arg;
	edges[l.unit][l.channel] = HAL_EXTI_OFF;
	edge_handler = handler;
	return 0;
}

void hal_capcom_edge(struct hal_capcom_line l, enum hal_exti_edge edge) {
	edges[l.unit][l.channel] = edge;
}

void hal_timer_init(hal_timer_t *t, void (*fn)(void *), void *arg) {
	(void)t;
	timer_fn = fn;
	timer_arg = arg;
}

void hal_timer_start(hal_timer_t *t, uint32_t ms) {
	(void)t;
	/* NuttX's: whole ticks of 10 ms, and one more so it is never short. */
	uint32_t ticks = (ms + 9) / 10;
	timer_ms = (ticks + 1) * 10 - now_ms % 10;
}

void hal_timer_stop(hal_timer_t *t) {
	(void)t;
	timer_ms = 0;
}

hal_irqstate_t hal_irq_save(void) {
	return 0;
}

void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
}

static char logged[128];
void hal_log(enum hal_log_level l, const char *fmt, ...) {
	va_list ap;

	(void)l;
	va_start(ap, fmt);
	vsnprintf(logged, sizeof(logged), fmt, ap);
	va_end(ap);
}

static const struct {
	uint8_t unit, channel, pin;
} capcom[3] = {{0, 6, FW89_GPIO_AC_RTS}, {1, 2, FW89_GPIO_AC_CTS}, {1, 6, FW89_GPIO_AC_DCD}};

/* The lines take another accessory's levels; an edge that is waited for interrupts. */
static void set(const char *lines) {
	bool before[3], fire = false;

	for (int i = 0; i < 3; i++)
		before[i] = level(capcom[i].pin);
	plugged = lines;
	for (int i = 0; i < 3; i++) {
		bool after = level(capcom[i].pin);
		if (after != before[i])
			fire |= edges[capcom[i].unit][capcom[i].channel] & (after ? HAL_EXTI_RISING : HAL_EXTI_FALLING);
	}
	if (fire && !asleep)
		edge_handler(0, NULL);
}

static uint32_t run(uint32_t ms) {
	uint32_t until = now_ms + ms, start = now_ms;

	while (timer_ms && now_ms + timer_ms <= until) {
		now_ms += timer_ms;
		timer_ms = 0;
		timer_fn(timer_arg);
	}
	uint32_t busy = now_ms - start;
	now_ms = until;
	return busy;
}

static void none(void) {
	set("0111");
	run(2000);
	CHECK(accessory_detect() == ACCESSORY_NONE, "not none");
	CHECK(uart && tx, "the UART without its pins");
	for (int i = 0; i < 3; i++) {
		CHECK(edges[capcom[i].unit][capcom[i].channel] == HAL_EXTI_FALLING, "line %d", i);
		CHECK(config[capcom[i].pin] == HAL_GPIO_IN_ALT(2), "pin %u", capcom[i].pin);
	}
}

static void check_headset(const char *lines, const char *held, enum accessory_headset_type type,
        unsigned out, unsigned button, unsigned unused, const char *name) {
	tx_lows = 0;
	set(lines);
	CHECK(!uart && tx, "%s: the console could hear itself", name);
	CHECK(accessory_detect() == ACCESSORY_OTHER, "%s: known at once", name);
	uint32_t took = run(1000);
	CHECK(took == 230 && tx_lows == 1 && tx_low_ms == 10, "%s: %u ms, AC_TX low %u ms", name, took,
	        tx_low_ms);
	CHECK(accessory_detect() == ACCESSORY_HEADSET, "%s not found: %s", name, logged);
	CHECK(accessory_headset_type() == type && strstr(logged, name), "%s: %s", name, logged);
	/* The stock's last write to each pin (STEREO and MONO in the tool). */
	CHECK(config[FW89_GPIO_AC_TX] == 0x700 && config[FW89_GPIO_AC_RX] == 0x100 && !uart, "%s: UART pins",
	        name);
	CHECK(config[capcom[out].pin] == 3 && config[capcom[button].pin] == 3 &&
	                config[capcom[unused].pin] == 0x100,
	        "%s: line pins", name);
	CHECK(edges[capcom[out].unit][capcom[out].channel] == HAL_EXTI_RISING, "%s: unplug", name);
	CHECK(accessory_headset() == ACCESSORY_HEADSET_IN, "%s: not in", name);
	set(held);
	CHECK(accessory_headset() == ACCESSORY_HEADSET_PRESSED && accessory_detect() == ACCESSORY_HEADSET,
	        "%s: button", name);
	set(lines);
	CHECK(accessory_headset() == ACCESSORY_HEADSET_IN, "%s: button up", name);
	set("0111");
	CHECK(accessory_headset() == ACCESSORY_HEADSET_GONE && accessory_detect() == ACCESSORY_NONE && uart,
	        "%s: not gone at once", name);
	none();

	/* Plugged in with the button held. */
	set(held);
	run(1000);
	CHECK(accessory_headset() == ACCESSORY_HEADSET_PRESSED && accessory_headset_type() == type,
	        "%s: plugged in held", name);
	none();
}

/* Every code there can be: each line fixed or following AC_TX either way. Only the four headset codes
 * are a headset (tools/re/stock_accessory.py HEADSETS). */
static void every_code(void) {
	static const char *const follow[4] = {"1", "0", "T", NULL};

	for (unsigned c = 0; c < 256; c++) {
		/* Bits: RTS low, DCD low, CTS low, RX high; low nibble with AC_TX high. */
		static char lines[5];
		static const uint8_t bit[4] = {3, 2, 0, 1}; /* of AC_RX, AC_CTS, AC_RTS, AC_DCD */
		bool possible = true;

		for (int i = 0; i < 4; i++) {
			bool high = (c >> bit[i] & 1) == (i == 0), low = (c >> (bit[i] + 4) & 1) == (i == 0);
			const char *f = high == low ? follow[high ? 0 : 1] : high ? follow[2] : NULL;
			possible = possible && f;
			lines[i] = f ? *f : '0';
		}
		if (!possible) /* the reverse of AC_TX: no accessory does it */
			continue;
		static char copy[256][5];
		memcpy(copy[c], lines, 5);
		set(copy[c]);
		run(3000);
		bool headset = c == 0x39 || c == 0x7D || c == 0x5C || c == 0x7E;
		CHECK((accessory_detect() == ACCESSORY_HEADSET) == headset, "code %02X (%s): %s", c, lines, logged);
		CHECK(uart == !headset && tx, "code %02X: AC_TX", c);
		none();
	}
}

static void check_no_edges(const char *when) {
	for (int i = 0; i < 3; i++)
		CHECK(edges[capcom[i].unit][capcom[i].channel] == HAL_EXTI_OFF, "%s: line %d still watched", when, i);
}

/* What is plugged in or pulled while the phone sleeps is found before its next sleep, or when somebody asks. */
static void sleeping(const char *lines, const char *held, enum accessory_headset_type type) {
	for (int ask = 0; ask < 2; ask++) {
		asleep = true;
		set(lines);
		tx_lows = 0;
		CHECK(ask ? accessory_detect() == ACCESSORY_OTHER : accessory_uart_peer(), "%s: plugged in asleep", lines);
		CHECK(!uart, "%s: AC_TX not taken", lines);
		/* Asked in the middle of each of its waits, the detection still runs once. */
		uint32_t took = 0;
		for (int i = 0; i < 50 && timer_ms; i++) {
			const uint32_t half = timer_ms / 2, left = timer_ms - half;
			now_ms += half;
			timer_ms = left;
			CHECK(accessory_uart_peer() && accessory_detect() == ACCESSORY_OTHER && timer_ms == left,
			        "%s: wait %d", lines, i);
			took += half + timer_ms;
			run(timer_ms);
		}
		CHECK(took == 230 && tx_lows == 1, "%s: %u ms, AC_TX low %u times", lines, took, tx_lows);
		CHECK(accessory_detect() == ACCESSORY_HEADSET && accessory_headset_type() == type, "%s: %s", lines, logged);
		set(held);
		CHECK(!accessory_uart_peer() && accessory_detect() == ACCESSORY_HEADSET, "%s: button", lines);
		CHECK(accessory_headset() == ACCESSORY_HEADSET_PRESSED && !timer_ms, "%s: button", lines);
		set(lines);
		set("0111");
		CHECK(ask ? accessory_detect() == ACCESSORY_NONE : !accessory_uart_peer(), "%s: pulled asleep", lines);
		CHECK(accessory_headset() == ACCESSORY_HEADSET_GONE && !timer_ms, "%s: pulled asleep", lines);
		asleep = false;
		none();
	}
}

/* The USB cable's code is 77. From its session on the lines are the USB controller's: nothing is
 * written to them, and their levels mean nothing, until it ends. */
static void usb(void) {
	uint32_t before[5];

	/* A stereo headset with its button held reads as the cable while AC_TX is low. */
	set("T00T");
	while (timer_ms) {
		CHECK(accessory_usb_sample(accessory_lines()) == ACCESSORY_USB_WAIT, "a headset taken for USB");
		run(timer_ms);
	}
	none();
	set("1000");
	CHECK(accessory_usb_sample(accessory_lines()) == ACCESSORY_USB_WAIT, "a data cable taken for USB");
	none();

	set("0000");
	CHECK(accessory_usb_sample(accessory_lines()) == ACCESSORY_USB_CANDIDATE, "USB at once");
	run(1000);
	tx_lows = 0;
	CHECK(uart && accessory_usb_sample(accessory_lines()) == ACCESSORY_USB_CANDIDATE && accessory_usb_confirm(), "USB");
	accessory_usb_session(true);
	check_no_edges("USB");
	memcpy(before, config + FW89_GPIO_AC_RX, sizeof(before));
	static const char *const levels[] = {"T10T", "0111", "T0T0", "1010", "0111"};
	for (int i = 0; i < 5; i++) {
		set(levels[i]);
		run(1000);
		CHECK(accessory_detect() == ACCESSORY_OTHER && accessory_headset() == ACCESSORY_HEADSET_GONE,
		        "USB: %s is an accessory", levels[i]);
	}
	CHECK(accessory_vibra_locked() && strstr(logged, "USB"), "USB: %s", logged);
	CHECK(uart && !tx_lows && !memcmp(before, config + FW89_GPIO_AC_RX, sizeof(before)), "USB: a pin written");
	check_no_edges("USB");
	accessory_usb_session(false);
	none();

	/* It begins while the detector looks at the cable, and ends with a headset in. */
	set("0000");
	run(50);
	accessory_usb_session(true);
	CHECK(!timer_ms, "USB: the detector goes on");
	set("T10T");
	accessory_usb_session(false);
	run(1000);
	CHECK(accessory_detect() == ACCESSORY_HEADSET, "after USB: %s", logged);
	none();
}

int main(void) {
	config[FW89_GPIO_AC_TX] = config[FW89_GPIO_AC_RX] = UART_PINS;
	accessory_init();
	none();
	CHECK(accessory_lines() == (ACCESSORY_TX | ACCESSORY_CTS | ACCESSORY_RTS | ACCESSORY_DCD), "lines");

	check_headset("T10T", "T00T", ACCESSORY_STEREO_HEADSET, 0, 1, 2, "stereo headset");
	check_headset("T0T1", "T0T0", ACCESSORY_MONO_HEADSET, 1, 2, 0, "mono headset");
	every_code();
	sleeping("T10T", "T00T", ACCESSORY_STEREO_HEADSET);
	sleeping("T0T1", "T0T0", ACCESSORY_MONO_HEADSET);
	usb();

	/* A data cable never loses the console, and characters change nothing. */
	tx_lows = 0;
	set("1000");
	CHECK(uart, "cable: the console is off");
	run(1000);
	CHECK(uart && !tx_lows && accessory_detect() == ACCESSORY_OTHER, "cable");
	set("0000");
	CHECK(accessory_detect() == ACCESSORY_OTHER, "cable: a character");
	/* The PC's handshake lines read as a headset's now; an accessory that is in isn't asked again. */
	set("1010");
	run(1000);
	set("1011");
	run(1000);
	CHECK(uart && !tx_lows && accessory_detect() == ACCESSORY_OTHER, "cable: handshake");
	none();

	/* Contacts that move: a cable's levels first, then the headset's. */
	set("1000");
	run(100);
	set("T10T");
	run(1000);
	CHECK(accessory_detect() == ACCESSORY_HEADSET, "slow plug: %s", logged);
	/* Swapped for a cable between two readings. */
	set("0111");
	set("1000");
	run(1000);
	CHECK(accessory_detect() == ACCESSORY_OTHER && uart, "swap: %s", logged);
	none();

	/* A pulse on a line is nothing. */
	set("0101");
	set("0111");
	none();

	if (failures)
		return 1;
	puts("test_accessory_sgold: all checks passed");
	return 0;
}
