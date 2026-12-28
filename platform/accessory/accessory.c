/* SPDX-License-Identifier: MIT */
/*
 * Accessory detection from the connector lines' codes (doc/hw/accessory.md facts 2-4, 8-11). A code
 * gives each of AC_RX, AC_CTS, AC_RTS and AC_DCD as 0, 1 or "follows AC_TX"; the lines are
 * matched with AC_TX's level as read, since the console UART owns AC_TX (idle high). A reading
 * that matches codes of different kinds is ACCESSORY_OTHER.
 *
 * While a headset is in, the UART has neither AC_TX nor AC_RX, as in the stocks (facts 14-16): AC_RX
 * follows AC_TX with some, and the console would hear itself. Plugging and unplugging interrupt.
 */
#include <stdbool.h>
#include <stddef.h>

#include <board.h>
#include <hal/capcom_edge.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <hal/usart.h>
#include <platform/accessory.h>

#define IN          (HAL_GPIO_MANUAL | HAL_GPIO_ENAQ)
#define EDGE_IN     HAL_GPIO_IN_ALT(2) /* the line's CAPCOM channel */
#define TX_RELEASED HAL_GPIO_MANUAL
#define SETTLE_MS   200u /* the stock's two waits of 100 ms */
#define AGAIN_MS    10u
#define TRIES       20u /* characters on AC_TX can spoil a reading */

enum {
	L0,
	L1,
	TX
};

struct code {
	uint8_t rx, cts, rts, dcd;
	uint8_t kind;
	bool uart; /* a UART peer: platform/accessory.h's accessory_uart_peer() */
	/* A headset's own lines (facts 9, 10): out is high once it is gone. */
	uint8_t out, button;
	uint8_t type; /* enum accessory_headset_type */
};

#define NONE       ACCESSORY_NONE, false, 0, 0, 0
#define SERIAL     ACCESSORY_OTHER, true, 0, 0, 0
#define OTHER      ACCESSORY_OTHER, false, 0, 0, 0
#define CABLE      ACCESSORY_HEADSET, false, ACCESSORY_RTS, 0, ACCESSORY_MUSIC_CABLE
#define MONO       ACCESSORY_HEADSET, false, ACCESSORY_RTS, ACCESSORY_DCD, ACCESSORY_MONO_HEADSET
#define STEREO     ACCESSORY_HEADSET, false, ACCESSORY_RTS, ACCESSORY_DCD, ACCESSORY_STEREO_HEADSET
#define S75_MONO   ACCESSORY_HEADSET, false, ACCESSORY_CTS, ACCESSORY_DCD, ACCESSORY_MONO_HEADSET
#define S75_STEREO ACCESSORY_HEADSET, false, ACCESSORY_RTS, ACCESSORY_CTS, ACCESSORY_STEREO_HEADSET

static const struct code codes_s75[] = {
        {L0, L1, L1, L1, NONE},
        {L1, L0, L0, L0, SERIAL},     /* data cable */
        {L0, L0, L0, L0, SERIAL},     /* USB cable */
        {L1, L1, L1, L1, SERIAL},     /* boot box */
        {L0, L1, L0, TX, OTHER},      /* desktop charger */
        {L0, TX, L1, L0, OTHER},      /* TTY */
        {TX, L1, L0, L0, OTHER},      /* TTY (x55) */
        {L0, L1, L1, L0, OTHER},      /* music set */
        {TX, L0, TX, L0, S75_MONO},   /* mono headset */
        {TX, L0, TX, L1, S75_MONO},   /* the same, its other button level */
        {TX, L1, L0, TX, S75_STEREO}, /* stereo headset */
        {TX, L0, L0, TX, S75_STEREO}, /* the same, its other button level */
        {L1, L1, L1, L0, OTHER},      /* ATC device */
        {L0, L1, L0, L1, OTHER},      /* A2I device */
};

static const struct code codes_other[] = {
        {L0, L0, L1, L1, NONE},
        {L1, L0, L0, L0, SERIAL},  /* data cable */
        {L1, L0, L1, L0, SERIAL},  /* the same, RTS high */
        {L0, L0, L1, L0, SERIAL},  /* the same, RX low too */
        {TX, L0, L0, L0, SERIAL},  /* USB cable */
        {L1, L0, L1, L1, SERIAL},  /* boot box */
        {L1, L0, L0, L1, SERIAL},  /* the same, RTS low */
        {L0, L0, L0, TX, OTHER},   /* TTY */
        {TX, TX, L0, TX, CABLE},   /* music cable */
        {TX, TX, L0, L1, MONO},    /* mono headset */
        {TX, TX, L0, L0, MONO},    /* the same, its other button level */
        {L0, TX, L0, L1, STEREO},  /* stereo headset */
        {L0, TX, L0, L0, STEREO},  /* the same, its other button level */
        {L1, L1, L1, L0, OTHER},   /* ATC device */
};

/* The code of the headset accessory_detect() found last. */
static const struct code *headset;
static unsigned int types; /* a bit for each enum accessory_headset_type its lines allow */
static int type = -1;      /* the one it is, once known */

/* Whose pins AC_TX and AC_RX are. The unplug lines, AC_RTS and the S75 mono headset's AC_CTS, are high
 * with nothing plugged in, and every headset holds its own low. */
static const struct watched {
	uint8_t pin, bit;
	struct hal_capcom_line capcom;
} watched[] = {
        {FW89_GPIO_AC_RTS, ACCESSORY_RTS, {1, 2}},
        {FW89_GPIO_AC_CTS, ACCESSORY_CTS, {0, 6}},
};
static enum {
	OFF,
	EMPTY,    /* waits for a line to fall */
	SETTLE,   /* the timer runs */
	OTHER_IN, /* no headset: waits for a line to rise */
	HEADSET_IN,
} state;
static hal_timer_t timer;
static unsigned int tries, alike;
static bool probing; /* line_with_tx() has AC_TX */
static bool keep_uart;
static uint32_t uart_tx;

uint32_t accessory_lines(void) {
	return (hal_gpio_read(FW89_GPIO_AC_RX) ? ACCESSORY_RX : 0) |
	       (hal_gpio_read(FW89_GPIO_AC_CTS) ? ACCESSORY_CTS : 0) |
	       (hal_gpio_read(FW89_GPIO_AC_RTS) ? ACCESSORY_RTS : 0) |
	       (hal_gpio_read(FW89_GPIO_AC_DCD) ? ACCESSORY_DCD : 0) |
	       (hal_gpio_read(FW89_GPIO_AC_TX) ? ACCESSORY_TX : 0);
}

static bool level(uint8_t want, bool tx) {
	return want == TX ? tx : want == L1;
}

static bool matches(const struct code *c, uint32_t l) {
	bool tx = l & ACCESSORY_TX;

	return level(c->rx, tx) == !!(l & ACCESSORY_RX) && level(c->cts, tx) == !!(l & ACCESSORY_CTS) &&
	       level(c->rts, tx) == !!(l & ACCESSORY_RTS) && level(c->dcd, tx) == !!(l & ACCESSORY_DCD);
}

/* Whether a UART peer's code matches. A code no accessory here has, with AC_RX high, counts too
   when unknown is set: only a peer's idle transmitter holds the line up. */
static bool uart_code(uint32_t l, bool unknown) {
	const bool s75 = fw89_board_is(FW89_PHONE_S75);
	const struct code *codes = s75 ? codes_s75 : codes_other;
	const size_t n = s75 ? sizeof(codes_s75) / sizeof(codes_s75[0])
	                     : sizeof(codes_other) / sizeof(codes_other[0]);
	bool known = false;

	for (size_t i = 0; i < n; i++) {
		if (!matches(&codes[i], l))
			continue;
		if (codes[i].uart)
			return true;
		known = true;
	}
	return unknown && !known && (l & ACCESSORY_RX);
}

enum accessory_usb_path accessory_usb_sample(uint32_t l) {
	uint32_t handshake = ACCESSORY_CTS | ACCESSORY_RTS | ACCESSORY_DCD;

	/* With AC_TX released a headset's lines can read as a USB cable's. */
	if (state == HEADSET_IN)
		return fw89_board_is(FW89_PHONE_S75) ? ACCESSORY_USB_WAIT : ACCESSORY_USB_UNKNOWN;

	/* S75v47 code 77 at A032CBB8. The UART still owns TX. */
	if (fw89_board_is(FW89_PHONE_S75))
		return (l & (handshake | ACCESSORY_RX)) ? ACCESSORY_USB_WAIT : ACCESSORY_USB_CANDIDATE;
	if (!(l & handshake) && !(l & ACCESSORY_RX) == !(l & ACCESSORY_TX))
		return ACCESSORY_USB_CANDIDATE;
	return uart_code(l, false) ? ACCESSORY_USB_WAIT : ACCESSORY_USB_UNKNOWN;
}

/* A line's level with AC_TX held high or low. */
static bool line_with_tx(unsigned int line, bool high) {
	probing = true;
	hal_gpio_config(FW89_GPIO_AC_TX,
	        HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT | (high ? HAL_GPIO_HIGH : 0));
	hal_msleep(10);
	bool l = hal_gpio_read(line);
	hal_irqstate_t s = hal_irq_save();
	hal_gpio_config(FW89_GPIO_AC_TX, state == HEADSET_IN ? TX_RELEASED : uart_tx);
	probing = false;
	hal_irq_restore(s);
	return l;
}

bool accessory_usb_loopback(void) {
	return !fw89_board_is(FW89_PHONE_S75);
}

bool accessory_usb_confirm(void) {
	return !accessory_usb_loopback() || !line_with_tx(FW89_GPIO_AC_RX, false);
}

/* accessory_detect() only reads the lines. */
void accessory_usb_session(bool on) {
	(void)on;
}

/* A character on AC_RX pulls it low, which reads as another code (the EL71's data cable) or as
   nothing plugged in (the boot box). */
#define PEER_GONE_US 100000u

static void look(void);
static void settle(void);

bool accessory_uart_peer(void) {
	static bool peer, missing;
	static uint32_t missing_us;

	look();
	if (state == HEADSET_IN)
		return peer = false;
	if (uart_code(accessory_lines(), true)) {
		peer = true;
		missing = false;
		return true;
	}
	if (!peer)
		return false;
	uint32_t now = hal_stm_us();
	if (!missing) {
		missing = true;
		missing_us = now;
	}
	peer = now - missing_us < PEER_GONE_US;
	return peer;
}

bool accessory_vibra_locked(void) {
	const bool s75 = fw89_board_is(FW89_PHONE_S75);
	const struct code *codes = s75 ? codes_s75 : codes_other;
	const size_t n = s75 ? sizeof(codes_s75) / sizeof(codes_s75[0])
	                     : sizeof(codes_other) / sizeof(codes_other[0]);
	uint32_t l = accessory_lines();
	bool locked = false;

	/* With AC_TX released a headset's lines can read as a cable's. */
	if (state == HEADSET_IN)
		return false;
	/* While AC_TX is low, in a character of the console's, a headset reads as a cable. */
	for (int i = 0; i < 1000 && !(l & ACCESSORY_TX); i++)
		l = accessory_lines();
	for (size_t i = 0; i < n; i++) {
		if (!matches(&codes[i], l))
			continue;
		if (codes[i].kind != ACCESSORY_OTHER)
			return false;
		locked = true;
	}
	return locked;
}

static enum accessory_kind detect(uint32_t l) {
	const struct code *found = NULL;
	unsigned int allowed = 0;

	const bool s75 = fw89_board_is(FW89_PHONE_S75);
	const struct code *codes = s75 ? codes_s75 : codes_other;
	const size_t n = s75 ? sizeof(codes_s75) / sizeof(codes_s75[0])
	                     : sizeof(codes_other) / sizeof(codes_other[0]);

	for (size_t i = 0; i < n; i++) {
		const struct code *c = &codes[i];

		if (!matches(c, l))
			continue;
		if (found && found->kind != c->kind)
			return ACCESSORY_OTHER;
		found = c;
		allowed |= 1u << c->type;
	}
	if (!found)
		return ACCESSORY_OTHER;
	if (found->kind == ACCESSORY_HEADSET) {
		headset = found;
		types = allowed;
	}
	return (enum accessory_kind)found->kind;
}

enum accessory_kind accessory_detect(void) {
	look();
	/* Its own lines alone until it is gone, as in the stocks (facts 9, 10). */
	if (state == HEADSET_IN)
		return ACCESSORY_HEADSET;
	uint32_t lines = accessory_lines();
	/* The S75 Music Set shares its idle code with the TTY. Neither pulls a
	 * headset interrupt line low (doc/hw/accessory.md, S75 Mobile Music Set). */
	if (fw89_board_is(FW89_PHONE_S75) &&
	    (lines & ~ACCESSORY_TX) == (ACCESSORY_CTS | ACCESSORY_RTS) &&
	    !probing && line_with_tx(FW89_GPIO_AC_CTS, false)) {
		static const struct code music_set = {
		        .out = ACCESSORY_DCD, .type = ACCESSORY_MUSIC_CABLE};
		headset = &music_set;
		types = 1u << music_set.type;
		return ACCESSORY_HEADSET;
	}
	enum accessory_kind kind = detect(lines);

	if (kind == ACCESSORY_HEADSET && state == OTHER_IN && !keep_uart) {
		hal_irqstate_t s = hal_irq_save();
		settle(); /* too many characters in the way before */
		hal_irq_restore(s);
	}

	if (kind != ACCESSORY_HEADSET)
		type = -1;
	return kind;
}

static void watch(uint32_t lines, enum hal_exti_edge edge) {
	for (size_t i = 0; i < sizeof(watched) / sizeof(watched[0]); i++)
		hal_capcom_edge(watched[i].capcom, watched[i].bit & lines ? edge : HAL_EXTI_OFF);
}

/* AC_CTS is low with nothing plugged in on the phones other than the S75. */
static uint32_t idle_high(void) {
	return fw89_board_is(FW89_PHONE_S75) ? ACCESSORY_RTS | ACCESSORY_CTS : ACCESSORY_RTS;
}

static uint32_t low(void) {
	return ~accessory_lines() & idle_high();
}

static void settle(void) {
	watch(0, HAL_EXTI_OFF);
	state = SETTLE;
	tries = alike = 0;
	hal_timer_start(&timer, SETTLE_MS);
}

static void empty(void) {
	state = EMPTY;
	watch(idle_high(), HAL_EXTI_FALLING);
	if (low()) /* before its edge was asked for */
		settle();
}

static void other_in(void) {
	uint32_t lines;

	state = OTHER_IN;
	do {
		lines = low();
		watch(lines, HAL_EXTI_RISING);
	} while (lines & ~low());
	if (!lines)
		empty();
}

/* The stocks' order: AC_RX, AC_TX, then the unplug line. */
static void take(void) {
	if (keep_uart) {
		other_in();
		return;
	}
	hal_usart0_connect(false);
	hal_gpio_config(FW89_GPIO_AC_RX, IN);
	hal_gpio_config(FW89_GPIO_AC_TX, TX_RELEASED);
	state = HEADSET_IN;
	watch(headset->out, HAL_EXTI_RISING);
}

static void give_back(void) {
	hal_usart0_connect(true);
	type = -1;
	empty();
}

/* What the lines say now, where an edge can have been missed: a deep sleep stops the CAPCOM units. */
static void look(void) {
	hal_irqstate_t s = hal_irq_save();

	if (state == HEADSET_IN) {
		if (accessory_lines() & headset->out)
			give_back();
	} else if (state == EMPTY) {
		if (low())
			settle();
	} else if (state == OTHER_IN && !low()) {
		empty();
	}
	hal_irq_restore(s);
}

static void on_edge(int irq, void *arg) {
	(void)irq;
	(void)arg;
	watch(0, HAL_EXTI_OFF);
	if (state == HEADSET_IN)
		give_back();
	else if (state == EMPTY)
		empty();
	else if (state == OTHER_IN)
		other_in();
}

static void on_timer(void *arg) {
	(void)arg;
	hal_irqstate_t s = hal_irq_save();

	if (probing) {
		hal_timer_start(&timer, AGAIN_MS);
	} else if (!low()) {
		empty();
	} else {
		alike = detect(accessory_lines()) == ACCESSORY_HEADSET ? alike + 1 : 0;
		if (alike == 2)
			take();
		else if (++tries == TRIES)
			other_in();
		else
			hal_timer_start(&timer, AGAIN_MS);
	}
	hal_irq_restore(s);
}

void accessory_keep_uart(void) {
	keep_uart = true;
}

void accessory_init(void) {
	hal_gpio_config(FW89_GPIO_AC_DCD, IN);
	if (state != OFF)
		return;
	uart_tx = hal_gpio_get_config(FW89_GPIO_AC_TX);
	hal_timer_init(&timer, on_timer, NULL);
	for (size_t i = 0; i < sizeof(watched) / sizeof(watched[0]); i++) {
		hal_gpio_config(watched[i].pin, EDGE_IN);
		if (hal_capcom_edge_attach(watched[i].capcom, on_edge, NULL) < 0)
			hal_log(HAL_LOG_ERR, "accessory: line %u has no interrupt", (unsigned int)i);
	}
	hal_irqstate_t s = hal_irq_save();
	empty();
	hal_irq_restore(s);
}

enum accessory_headset_type accessory_headset_type(void) {
	if (!headset)
		return ACCESSORY_STEREO_HEADSET;
	/* A reading with AC_TX low allows more types than one with it high. */
	if (type >= 0 && types & 1u << type)
		return (enum accessory_headset_type)type;
	if (!(types & (types - 1)))
		type = headset->type;
	else if (types & 1u << ACCESSORY_STEREO_HEADSET && !line_with_tx(FW89_GPIO_AC_RX, true))
		type = ACCESSORY_STEREO_HEADSET;
	else
		type = line_with_tx(FW89_GPIO_AC_DCD, false) ? ACCESSORY_MONO_HEADSET
		                                             : ACCESSORY_MUSIC_CABLE;
	return (enum accessory_headset_type)type;
}

enum accessory_headset accessory_headset(void) {
	uint32_t l = accessory_lines();

	if (!headset || (l & headset->out))
		return ACCESSORY_HEADSET_GONE;
	return headset->button && !(l & headset->button) ? ACCESSORY_HEADSET_PRESSED
	                                                 : ACCESSORY_HEADSET_IN;
}
