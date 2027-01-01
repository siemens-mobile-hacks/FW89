/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD phones' connector (doc/hw/sgold-accessory.md): the stock's detection on its line
 * interrupts and timers, all of it in interrupt context. A headset's AC_RX follows AC_TX, so while
 * one is in the UART has neither pin, as in the stock, and the console can't hear itself.
 */
#include <stddef.h>

#include <board.h>
#include <hal/capcom_edge.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/usart.h>
#include <platform/accessory.h>

#define LINE_IN   HAL_GPIO_IN_ALT(2) /* AC_CTS, AC_RTS, AC_DCD: their CAPCOM channels */
#define RX_IN     HAL_GPIO_IN_ALT(3) /* AC_RX: EXTI2, which FW89 only reads */
#define RELEASED  HAL_GPIO_MANUAL
#define TX_HIGH   (HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT | HAL_GPIO_HIGH)
#define TX_LOW    (HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT)
#define SETTLE_MS 200u /* the stock's two waits of 100 ms */
#define READ_MS   0u /* from one OS tick to the next: the stock's 10 ms */
#define TRIES     5u

/* Bits of a reading, as the stock packs them; its code is (reading with AC_TX low) << 4 | (with it
 * high). A line's bit is 1 where it differs from nothing plugged in. */
#define RTS_LOW 0x1u
#define DCD_LOW 0x2u
#define CTS_LOW 0x4u
#define RX_HIGH 0x8u
#define LINES   (RTS_LOW | DCD_LOW | CTS_LOW)

enum { RTS, DCD, CTS, NLINES };

static const struct {
	uint8_t pin;
	struct hal_capcom_line capcom;
} line[NLINES] = {
        [RTS] = {FW89_GPIO_AC_RTS, {0, 6}},
        [DCD] = {FW89_GPIO_AC_DCD, {1, 6}},
        [CTS] = {FW89_GPIO_AC_CTS, {1, 2}},
};

static const struct headset {
	uint8_t codes[2]; /* the button up, held */
	uint8_t out, button;
	uint8_t type; /* enum accessory_headset_type */
} headsets[] = {
        {{0x39, 0x7D}, RTS, CTS, ACCESSORY_STEREO_HEADSET},
        {{0x5C, 0x7E}, CTS, DCD, ACCESSORY_MONO_HEADSET},
};

enum state {
	OFF,
	EMPTY,
	SETTLE,
	READ_HIGH,
	READ_LOW,
	OTHER, /* no headset: until every line is high again */
	HEADSET,
	USB, /* the USB controller has the lines */
};

static volatile uint8_t state;
static const struct headset *volatile found;
static volatile uint8_t code;
static unsigned int tries;
static bool taken; /* AC_TX and AC_RX, from the UART */
static hal_timer_t timer;

static unsigned int reading(void) {
	unsigned int r = hal_gpio_read(FW89_GPIO_AC_RX) ? RX_HIGH : 0;

	for (unsigned int i = 0; i < NLINES; i++)
		r |= hal_gpio_read(line[i].pin) ? 0 : 1u << i;
	return r;
}

static void watch(unsigned int lines, enum hal_exti_edge edge) {
	for (unsigned int i = 0; i < NLINES; i++)
		hal_capcom_edge(line[i].capcom, lines & 1u << i ? edge : HAL_EXTI_OFF);
}

/* The lines of a headset's codes with AC_TX high. A charger or a cable can have them too. */
static bool may_be_headset(unsigned int r) {
	r &= LINES;
	return r == (headsets[0].codes[0] & LINES) || r == (headsets[0].codes[1] & LINES) ||
	       r == (headsets[1].codes[0] & LINES) || r == (headsets[1].codes[1] & LINES);
}

static void take(void) {
	if (taken)
		return;
	taken = true;
	hal_gpio_config(FW89_GPIO_AC_TX, TX_HIGH);
	hal_usart0_connect(false);
	hal_gpio_config(FW89_GPIO_AC_RX, RX_IN);
}

static void give_back(void) {
	if (taken)
		hal_usart0_connect(true);
	taken = false;
}

static void settle(void) {
	watch(0, HAL_EXTI_OFF);
	state = SETTLE;
	if (may_be_headset(reading()))
		take();
	hal_timer_start(&timer, SETTLE_MS);
}

static void empty(void) {
	give_back();
	found = NULL;
	code = 0;
	tries = 0;
	state = EMPTY;
	watch(LINES, HAL_EXTI_FALLING);
	/* A line that fell before its edge was asked for. */
	if (reading() & LINES)
		settle();
}

/* The end of an accessory that is no headset shows on a line it holds low. One that follows AC_TX
 * would interrupt with every character sent: AC_DCD does with a charger, so it comes last. */
static void other(void) {
	unsigned int low, one;

	give_back();
	state = OTHER;
	do {
		low = reading() & LINES;
		one = low & RTS_LOW ? RTS_LOW : low & CTS_LOW ? CTS_LOW : low;
		watch(one, HAL_EXTI_RISING);
	} while (one && !(reading() & one)); /* it rose before its edge was asked for */
	if (!one)
		empty();
}

static void headset_in(const struct headset *h) {
	found = h;
	state = HEADSET;
	for (unsigned int i = 0; i < NLINES; i++)
		if (i != h->out && i != h->button)
			hal_gpio_config(line[i].pin, RELEASED);
	hal_gpio_config(FW89_GPIO_AC_RX, RELEASED);
	watch(1u << h->out, HAL_EXTI_RISING);
}

static void lines_in(void) {
	for (unsigned int i = 0; i < NLINES; i++)
		hal_gpio_config(line[i].pin, LINE_IN);
}

static void headset_gone(void) {
	lines_in();
	empty();
}

static void decide(void) {
	for (size_t i = 0; i < sizeof(headsets) / sizeof(headsets[0]); i++) {
		if (code == headsets[i].codes[0] || code == headsets[i].codes[1]) {
			headset_in(&headsets[i]);
			return;
		}
	}
	/* Contacts still moving; the stock begins again for as long as it takes. */
	if (++tries < TRIES)
		settle();
	else
		other();
}

static void on_timer(void *arg) {
	(void)arg;
	unsigned int r = reading();

	switch (state) {
		case SETTLE:
			if (!(r & LINES)) {
				empty();
			} else if (!may_be_headset(r)) {
				other();
			} else {
				take();
				state = READ_HIGH;
				hal_timer_start(&timer, READ_MS);
			}
			break;
		case READ_HIGH:
			code = (uint8_t)r;
			hal_gpio_config(FW89_GPIO_AC_TX, TX_LOW);
			state = READ_LOW;
			hal_timer_start(&timer, READ_MS);
			break;
		case READ_LOW:
			hal_gpio_config(FW89_GPIO_AC_TX, TX_HIGH);
			code = (uint8_t)(code | r << 4);
			decide();
			break;
		default:
			break;
	}
}

/* What the lines say now, where an edge can have been missed: a deep sleep can stop the CAPCOM units.
 * While the detection runs, its timer looks. */
static void look(void) {
	hal_irqstate_t s = hal_irq_save();

	if (state == HEADSET) {
		if (hal_gpio_read(line[found->out].pin))
			headset_gone();
	} else if (state == EMPTY) {
		if (reading() & LINES)
			settle();
	} else if (state == OTHER && !(reading() & LINES)) {
		empty();
	}
	hal_irq_restore(s);
}

static void on_edge(int irq, void *arg) {
	(void)irq;
	(void)arg;
	watch(0, HAL_EXTI_OFF);
	if (state == HEADSET) {
		headset_gone();
	} else if (state == EMPTY) {
		/* A pulse is gone again by now; empty() looks. */
		empty();
	} else if (state == OTHER) {
		other();
	}
}

void accessory_init(void) {
	if (state != OFF)
		return;
	hal_timer_init(&timer, on_timer, NULL);
	for (unsigned int i = 0; i < NLINES; i++) {
		hal_gpio_config(line[i].pin, LINE_IN);
		if (hal_capcom_edge_attach(line[i].capcom, on_edge, NULL) < 0)
			hal_log(HAL_LOG_ERR, "accessory: line %u has no interrupt", i);
	}
	hal_irqstate_t s = hal_irq_save();
	empty();
	hal_irq_restore(s);
}

uint32_t accessory_lines(void) {
	unsigned int r = reading();

	return (r & RX_HIGH ? ACCESSORY_RX : 0) | (r & CTS_LOW ? 0 : ACCESSORY_CTS) |
	       (r & RTS_LOW ? 0 : ACCESSORY_RTS) | (r & DCD_LOW ? 0 : ACCESSORY_DCD) |
	       (hal_gpio_read(FW89_GPIO_AC_TX) ? ACCESSORY_TX : 0);
}

/* What a tester's log needs: a headset that isn't one of the stock's codes shows up here. */
static void report(void) {
	static uint8_t last_state, last_code;
	static const char *const names[] = {
	        [ACCESSORY_STEREO_HEADSET] = "stereo headset", [ACCESSORY_MONO_HEADSET] = "mono headset"};
	const struct headset *h = found;
	const uint8_t s = state, c = code;

	if ((s == last_state && c == last_code) || (s != EMPTY && s != OTHER && s != HEADSET && s != USB) ||
	        (s == EMPTY && last_state == OFF))
		return;
	last_state = s;
	last_code = c;
	hal_log(HAL_LOG_INFO, "accessory: %s, code %02x, lines %02x",
	        s == EMPTY ? "none" : s == HEADSET && h ? names[h->type] : s == USB ? "USB" : "other",
	        c, (unsigned)accessory_lines());
}

enum accessory_kind accessory_detect(void) {
	look();
	report();
	if (state == HEADSET)
		return ACCESSORY_HEADSET;
	return state == USB || reading() ? ACCESSORY_OTHER : ACCESSORY_NONE;
}

/* Any accessory that is no headset, a charger too, and one that is still being told apart. AC_RX high
 * alone is a boot box, which no line of the detection shows. */
bool accessory_uart_peer(void) {
	look();
	const uint8_t s = state;

	return s != HEADSET && (s != EMPTY || hal_gpio_read(FW89_GPIO_AC_RX));
}

bool accessory_vibra_locked(void) {
	return state == OTHER || state == USB;
}

enum accessory_headset_type accessory_headset_type(void) {
	const struct headset *h = found;

	return h ? (enum accessory_headset_type)h->type : ACCESSORY_STEREO_HEADSET;
}

enum accessory_headset accessory_headset(void) {
	const struct headset *h = found;

	if (!h || hal_gpio_read(line[h->out].pin))
		return ACCESSORY_HEADSET_GONE;
	return hal_gpio_read(line[h->button].pin) ? ACCESSORY_HEADSET_IN : ACCESSORY_HEADSET_PRESSED;
}

/* The stocks' code 77: every line low while AC_TX is high (CX75v25 A0BA6064, S66v34 A0C8A0CC). They
 * decide by it alone, as the S75's does. While the detector has AC_TX it can be low, and a stereo
 * headset whose button is held then reads the same. */
enum accessory_usb_path accessory_usb_sample(uint32_t lines) {
	uint32_t high = lines & (ACCESSORY_RX | ACCESSORY_CTS | ACCESSORY_RTS | ACCESSORY_DCD);
	return taken || high ? ACCESSORY_USB_WAIT : ACCESSORY_USB_CANDIDATE;
}

bool accessory_usb_loopback(void) {
	return false;
}

bool accessory_usb_confirm(void) {
	return true;
}

/* hal/src/usb/usb.c takes the five pins as it finds them and gives them back so. */
void accessory_usb_session(bool on) {
	if (state == OFF)
		return;
	hal_irqstate_t s = hal_irq_save();
	if (on) {
		hal_timer_stop(&timer);
		watch(0, HAL_EXTI_OFF);
		lines_in();
		give_back();
		found = NULL;
		code = 0;
		state = USB;
	} else {
		empty();
	}
	hal_irq_restore(s);
}
