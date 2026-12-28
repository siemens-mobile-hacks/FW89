/* SPDX-License-Identifier: MIT */
/* platform/accessory's line codes for this board (doc/hw/accessory.md facts 2-4, 8-11), with AC_TX
 * high (a phone's idle UART) and low (the emulator, doc/emu-gaps). */
#include <stdbool.h>
#include <stdio.h>

#include <board.h>
#include <hal/capcom_edge.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <hal/usart.h>
#include <platform/accessory.h>

static bool pins[HAL_GPIO_PINS];
static int failures;
static uint32_t now_us;

uint32_t hal_stm_us(void) {
	return now_us;
}

bool hal_gpio_read(unsigned int pin) {
	return pin < HAL_GPIO_PINS && pins[pin];
}

/* The cable's code; what is written to AC_TX moves the lines that follow it. */
static const char *plugged;
#define UART_TX 0x123u
static uint32_t tx_config = UART_TX;
static unsigned tx_low_ms;
static void set(const char *code, bool tx);

void hal_gpio_config(unsigned int pin, uint32_t config) {
	if (pin != FW89_GPIO_AC_TX)
		return;
	tx_config = config;
	/* Released it floats: low, the worse of the two for the codes. */
	set(plugged, config == UART_TX || (config & HAL_GPIO_HIGH));
}

uint32_t hal_gpio_get_config(unsigned int pin) {
	return pin == FW89_GPIO_AC_TX ? tx_config : 0;
}

void hal_msleep(uint32_t ms) {
	tx_low_ms += pins[FW89_GPIO_AC_TX] ? 0 : ms;
}

/* The unplug lines' interrupts, and the one timer. They run only in plug(). */
static struct edge {
	enum hal_exti_edge edge;
	hal_irq_handler_t handler;
} edges[2]; /* AC_CTS (CAPCOM0), AC_RTS (CAPCOM1) */
static void (*timer_fn)(void *arg);
static bool timer_on, connected = true;

int hal_capcom_edge_attach(struct hal_capcom_line l, hal_irq_handler_t handler, void *arg) {
	(void)arg;
	if (l.channel != (l.unit ? 2 : 6))
		return -1;
	edges[l.unit].handler = handler;
	return 0;
}

void hal_capcom_edge(struct hal_capcom_line l, enum hal_exti_edge edge) {
	edges[l.unit].edge = edge;
}

void hal_timer_init(hal_timer_t *t, void (*fn)(void *arg), void *arg) {
	(void)t;
	(void)arg;
	timer_fn = fn;
}

void hal_timer_start(hal_timer_t *t, uint32_t ms) {
	(void)t;
	(void)ms;
	timer_on = true;
}

void hal_usart0_connect(bool on) {
	connected = on;
	if (on)
		hal_gpio_config(FW89_GPIO_AC_TX, UART_TX);
}

hal_irqstate_t hal_irq_save(void) {
	return 0;
}

void hal_irq_restore(hal_irqstate_t s) {
	(void)s;
}

void hal_log(enum hal_log_level level, const char *format, ...) {
	(void)level;
	fprintf(stderr, "%s\n", format);
	failures++;
}

/* rx, cts, rts, dcd: '0', '1' or 'T' (follows AC_TX). */
static void set(const char *code, bool tx) {
	const unsigned int lines[4] = {
	        FW89_GPIO_AC_RX, FW89_GPIO_AC_CTS, FW89_GPIO_AC_RTS, FW89_GPIO_AC_DCD};

	plugged = code;
	pins[FW89_GPIO_AC_TX] = tx;
	for (int i = 0; i < 4; i++)
		pins[lines[i]] = code[i] == 'T' ? tx : code[i] == '1';
}

static void check(const char *code, bool tx, enum accessory_kind want, const char *what) {
	set(code, tx);
	enum accessory_kind got = accessory_detect();

	if (got != want) {
		fprintf(stderr, "%s (%s, TX %d): %d, expected %d\n", what, code, tx, got, want);
		failures++;
	}
}

#define GONE    ACCESSORY_HEADSET_GONE
#define IN      ACCESSORY_HEADSET_IN
#define PRESSED ACCESSORY_HEADSET_PRESSED

/* A headset found with `before`, then the lines read `now`. */
static void check_headset(const char *before, const char *now, bool tx, int want, const char *what) {
	set(before, true);
	accessory_detect();
	set(now, tx);
	int got = accessory_headset();
	if (got != want) {
		fprintf(stderr, "%s (%s, then %s, TX %d): %d, expected %d\n", what, before, now, tx, got,
		        want);
		failures++;
	}
}

/* Which headset, and how long AC_TX was held low for it. */
static void check_type_tx(const char *code, bool tx, int want, unsigned low_ms, const char *what) {
	set(code, tx);
	accessory_detect();
	tx_low_ms = 0;
	int got = accessory_headset_type();
	if (got != want || tx_low_ms != low_ms || tx_config != 0x123) {
		fprintf(stderr, "%s (%s): type %d after %u ms, TX %x\n", what, code, got, tx_low_ms,
		        (unsigned)tx_config);
		failures++;
	}
}

static void check_type(const char *code, int want, unsigned low_ms, const char *what) {
	check_type_tx(code, true, want, low_ms, what);
}

static void check_locked(const char *code, bool want, const char *what) {
	set(code, true);
	if (accessory_vibra_locked() != want) {
		fprintf(stderr, "%s (%s): the motor locked %d, expected %d\n", what, code, !want, want);
		failures++;
	}
}

/* The SCCU sleep's cable veto (D86): the UART peers only. */
static void check_uart(const char *code, bool tx, enum accessory_kind kind, bool want, const char *what) {
	/* The accessory before it is long gone. */
	check(code, tx, kind, what);
	accessory_uart_peer();
	now_us += 200000;
	if (accessory_uart_peer() != want) {
		fprintf(stderr, "%s (%s, TX %d): UART peer %d, expected %d\n", what, code, tx, !want, want);
		failures++;
	}
}

/* A peer stays one while characters arrive (AC_RX low at a reading), and is gone with its cable. */
static void check_receiving(const char *idle, const char *low, const char *none, const char *what) {
	bool ok;

	set(idle, true);
	ok = accessory_uart_peer();
	for (int i = 0; i < 50; i++) {
		now_us += 3000000; /* a quiet line in between: the idle thread looks once per wake-up */
		set(low, true);
		ok = ok && accessory_uart_peer();
		now_us += 90;
		set(idle, true);
		ok = ok && accessory_uart_peer();
	}
	set(none, true);
	ok = ok && accessory_uart_peer();
	now_us += 200000;
	if (!ok || accessory_uart_peer()) {
		fprintf(stderr, "%s (%s, receiving %s, then %s): UART peer wrong\n", what, idle, low, none);
		failures++;
	}
}

static void check_usb(const char *code, bool tx, enum accessory_usb_path want, const char *what) {
	set(code, tx);
	enum accessory_usb_path got = accessory_usb_sample(accessory_lines());
	if (got != want) {
		fprintf(stderr, "%s (%s, TX %d): USB %d, expected %d\n", what, code, tx, got, want);
		failures++;
	}
}

/* The console gets AC_TX back as it was. */
static void check_confirm(const char *code, bool want, unsigned low_ms, const char *what) {
	set(code, true);
	tx_low_ms = 0;
	bool got = accessory_usb_confirm();
	if (got != want || tx_low_ms != low_ms || tx_config != 0x123) {
		fprintf(stderr, "%s (%s): confirmed %d after %u ms, TX %x\n", what, code, got, tx_low_ms,
		        (unsigned)tx_config);
		failures++;
	}
}

/* The connector's change with its interrupts, or without them as in a deep sleep, and then the timer;
 * AC_TX is low, a character going out, in the first `busy` readings. */
static void plug(const char *code, bool asleep, int busy) {
	const unsigned int lines[] = {FW89_GPIO_AC_CTS, FW89_GPIO_AC_RTS};
	bool before[2];

	for (int i = 0; i < 2; i++)
		before[i] = pins[lines[i]];
	set(code, tx_config == UART_TX);
	for (int i = 0; i < 2 && !asleep; i++)
		if (pins[lines[i]] != before[i] &&
		        edges[i].edge == (before[i] ? HAL_EXTI_FALLING : HAL_EXTI_RISING))
			edges[i].handler(0, NULL);
	if (asleep)
		accessory_uart_peer();
	for (int n = 0; timer_on && n < 100; n++) {
		if (tx_config == UART_TX)
			set(code, n >= busy);
		timer_on = false;
		timer_fn(NULL);
	}
	if (tx_config == UART_TX)
		set(code, true);
}

static void expect(bool ok, const char *code, const char *what) {
	if (!ok) {
		fprintf(stderr, "%s: %s (connected %d, TX %x)\n", code, what, connected, (unsigned)tx_config);
		failures++;
	}
}

/* The UART gives AC_TX and AC_RX up while a headset is in, and only then. */
static void check_pins(const char *none, const char *up, const char *held, int want) {
	for (int way = 0; way < 4; way++) {
		const bool asleep = way & 1;
		const int busy = way & 2 ? 25 : 0;

		plug(up, asleep, busy);
		if (busy) /* a reading by audiod then starts it again */
			expect(accessory_detect() == ACCESSORY_HEADSET, up, "not read");
		plug(up, false, 0);
		expect(!connected && tx_config == HAL_GPIO_MANUAL, up, "the UART still has the pins");
		expect(accessory_detect() == ACCESSORY_HEADSET && accessory_headset() == IN, up, "not in");
		expect((int)accessory_headset_type() == want, up, "wrong type");
		expect(!connected && tx_config == HAL_GPIO_MANUAL, up, "pins changed by the type's question");
		expect(accessory_usb_sample(accessory_lines()) != ACCESSORY_USB_CANDIDATE, up, "a USB cable");
		plug(held, false, 0);
		expect(accessory_headset() == PRESSED && accessory_detect() == ACCESSORY_HEADSET, held, "not pressed");
		expect(accessory_usb_sample(accessory_lines()) != ACCESSORY_USB_CANDIDATE, held, "a USB cable");
		expect(!accessory_uart_peer() && !connected, held, "a UART peer");
		set(held, false); /* AC_TX is let go: nothing holds it high */
		expect(!accessory_vibra_locked(), held, "the motor locked");
		set(held, true);
		plug(up, false, 0);
		expect(accessory_headset() == IN, up, "not let go");
		plug(none, asleep, 0);
		expect(connected && tx_config == UART_TX, none, "the pins didn't come back");
		expect(accessory_detect() == ACCESSORY_NONE && accessory_headset() == GONE, none, "still in");

		plug(held, asleep, 0);
		expect(!connected && accessory_headset() == PRESSED, held, "in with the button held");
		plug(none, true, 0);
		plug("1000", asleep, 0);
		expect(connected && accessory_uart_peer() && accessory_detect() == ACCESSORY_OTHER, "1000",
		        "the data cable isn't the UART's");
		plug(none, asleep, 0);
		now_us += 200000;
		accessory_uart_peer();
		now_us += 200000;
		expect(connected && !accessory_uart_peer(), none, "still a peer");
	}
}

int main(void) {
	accessory_init();
#if FW89_IMAGE_HAS_S75
	check("0111", true, ACCESSORY_NONE, "none");
	check("0111", false, ACCESSORY_NONE, "none");
	check("T10T", true, ACCESSORY_HEADSET, "stereo headset");
	check("T0T0", true, ACCESSORY_HEADSET, "mono headset");
	check("T00T", true, ACCESSORY_HEADSET, "stereo headset, button");
	check("T0T1", true, ACCESSORY_HEADSET, "mono headset, button");
	check_headset("T10T", "T00T", true, PRESSED, "stereo headset, button");
	check_headset("T10T", "T10T", false, IN, "stereo headset, TX low");
	check_headset("T10T", "0111", true, GONE, "stereo headset pulled");
	check_headset("T0T1", "T0T0", false, PRESSED, "mono headset, button");
	check_headset("T0T0", "T0T1", true, IN, "mono headset, button let go");
	check_headset("T0T0", "0111", true, GONE, "mono headset pulled");
	check_type("T10T", ACCESSORY_STEREO_HEADSET, 0, "stereo headset");
	check_type("T0T0", ACCESSORY_MONO_HEADSET, 0, "mono headset");
	check_type("T00T", ACCESSORY_STEREO_HEADSET, 0, "stereo headset, button");
	check_type("T0T1", ACCESSORY_MONO_HEADSET, 0, "mono headset, button");
	check("1000", true, ACCESSORY_OTHER, "data cable");
	check("010T", true, ACCESSORY_OTHER, "desktop charger");
	check_locked("0111", false, "none");
	check_locked("T10T", false, "stereo headset");
	check_locked("T0T0", false, "mono headset");
	check_locked("0110", true, "music set");
	check("0T10", true, ACCESSORY_OTHER, "TTY, CTS follows TX");
	check("0110", true, ACCESSORY_HEADSET, "IMS-700");
	check_type("0110", ACCESSORY_MUSIC_CABLE, 0, "IMS-700 stereo output");
	check_headset("0110", "0110", true, IN, "IMS-700 has no button");
	check_headset("0110", "0111", true, GONE, "IMS-700 pulled");
	check_locked("010T", true, "desktop charger");
	check_locked("0000", true, "USB cable");
	check_locked("1000", true, "data cable");
	check_uart("0111", true, ACCESSORY_NONE, false, "none");
	check_uart("1000", true, ACCESSORY_OTHER, true, "data cable");
	check_uart("0000", true, ACCESSORY_OTHER, true, "USB cable");
	check_uart("1111", true, ACCESSORY_OTHER, true, "boot box");
	check_uart("010T", true, ACCESSORY_OTHER, false, "desktop charger");
	check_uart("T10T", true, ACCESSORY_HEADSET, false, "stereo headset");
	check_receiving("1111", "0111", "0111", "boot box");
	check_receiving("1000", "0000", "0111", "data cable");
	/* Stock code 77 requires four low inputs, independent of the console TX level. */
	for (unsigned levels = 0; levels < 32; ++levels) {
		pins[FW89_GPIO_AC_RX] = levels & ACCESSORY_RX;
		pins[FW89_GPIO_AC_CTS] = levels & ACCESSORY_CTS;
		pins[FW89_GPIO_AC_RTS] = levels & ACCESSORY_RTS;
		pins[FW89_GPIO_AC_DCD] = levels & ACCESSORY_DCD;
		pins[FW89_GPIO_AC_TX] = levels & ACCESSORY_TX;
		enum accessory_usb_path want = (levels & ~ACCESSORY_TX) ? ACCESSORY_USB_WAIT : ACCESSORY_USB_CANDIDATE;
		if (accessory_usb_sample(accessory_lines()) != want) {
			fprintf(stderr, "S75 USB detection failed for levels %x\n", levels);
			failures++;
		}
	}
	check_usb("0000", true, ACCESSORY_USB_CANDIDATE, "USB cable");
	check_usb("0111", true, ACCESSORY_USB_WAIT, "none");
	check_confirm("0000", true, 0, "USB cable");
	/* With TX low the headsets read as the charger and the USB cable. */
	check("T10T", false, ACCESSORY_OTHER, "stereo headset");
	check("T0T0", false, ACCESSORY_OTHER, "mono headset");
	plug("0111", false, 0);
	check_pins("0111", "T10T", "T00T", ACCESSORY_STEREO_HEADSET);
	check_pins("0111", "T0T1", "T0T0", ACCESSORY_MONO_HEADSET);
#else
	check("0011", true, ACCESSORY_NONE, "none");
	check("0011", false, ACCESSORY_NONE, "none");
	check("0T01", true, ACCESSORY_HEADSET, "stereo headset");
	check("0T01", false, ACCESSORY_HEADSET, "stereo headset");
	check("TT01", true, ACCESSORY_HEADSET, "mono headset");
	check("TT01", false, ACCESSORY_HEADSET, "mono headset");
	check("0T00", true, ACCESSORY_HEADSET, "stereo headset, button");
	check("TT00", true, ACCESSORY_HEADSET, "mono headset, button");
	check_headset("0T01", "0T00", true, PRESSED, "stereo headset, button");
	check_headset("0T01", "0T00", false, PRESSED, "stereo headset, button, TX low");
	check_headset("TT01", "1111", true, GONE, "mono headset, half pulled");
	check_headset("TT01", "0011", true, GONE, "mono headset pulled");
	check_headset("0T00", "0T01", true, IN, "stereo headset, button let go");
	check("TT0T", true, ACCESSORY_HEADSET, "music cable");
	check("0011", true, ACCESSORY_NONE, "none");
	check_type("TT0T", ACCESSORY_MUSIC_CABLE, 10, "music cable");
	check_type("TT0T", ACCESSORY_MUSIC_CABLE, 0, "music cable, asked already");
	check_type("0T01", ACCESSORY_STEREO_HEADSET, 0, "stereo headset");
	check_type("TT01", ACCESSORY_MONO_HEADSET, 10, "mono headset");
	check_type("TT00", ACCESSORY_MONO_HEADSET, 0, "mono headset, button");
	check_type("TT01", ACCESSORY_MONO_HEADSET, 0, "mono headset, button let go");
	check("0011", true, ACCESSORY_NONE, "none");
	check_type("TT0T", ACCESSORY_MUSIC_CABLE, 10, "music cable after the mono headset");
	/* Read while a character goes out. */
	check("0011", true, ACCESSORY_NONE, "none");
	check_type_tx("TT01", false, ACCESSORY_MONO_HEADSET, 10, "mono headset, TX low");
	check_type_tx("TT01", false, ACCESSORY_MONO_HEADSET, 0, "mono headset, TX low, known");
	check("0011", true, ACCESSORY_NONE, "none");
	check_type_tx("0T01", false, ACCESSORY_STEREO_HEADSET, 0, "stereo headset, TX low");
	check_type("TT01", ACCESSORY_MONO_HEADSET, 10, "mono headset in the stereo one's place");
	check("TT0T", false, ACCESSORY_OTHER, "music cable (reads as the USB cable)");
	check("1000", false, ACCESSORY_OTHER, "data cable");
	check("000T", true, ACCESSORY_OTHER, "TTY");
	check("1110", true, ACCESSORY_OTHER, "ATC device");
	check_locked("0011", false, "none");
	check_locked("0T01", false, "stereo headset");
	check_locked("TT01", false, "mono headset");
	check_locked("T000", true, "USB cable");
	check_locked("1000", true, "data cable");
	check_locked("0111", false, "an unknown code");
	check_uart("0011", true, ACCESSORY_NONE, false, "none");
	check_uart("1000", true, ACCESSORY_OTHER, true, "data cable");
	check_uart("T000", true, ACCESSORY_OTHER, true, "USB cable");
	check_usb("T000", true, ACCESSORY_USB_CANDIDATE, "USB cable");
	check_usb("T000", false, ACCESSORY_USB_CANDIDATE, "USB cable");
	check_usb("1000", true, ACCESSORY_USB_CANDIDATE, "data cable, console idle");
	check_usb("1000", false, ACCESSORY_USB_WAIT, "data cable, console busy");
	check_usb("1010", true, ACCESSORY_USB_WAIT, "data cable, RTS high");
	check_usb("0010", true, ACCESSORY_USB_WAIT, "data cable, RTS high, RX low");
	check_usb("1011", true, ACCESSORY_USB_WAIT, "boot box");
	check_usb("0011", true, ACCESSORY_USB_UNKNOWN, "none");
	check_confirm("T000", true, 10, "USB cable");
	check_confirm("1000", false, 10, "data cable");
	check_uart("1011", true, ACCESSORY_OTHER, true, "boot box");
	check_uart("1001", true, ACCESSORY_OTHER, true, "boot box, RTS low");
	check_uart("1010", true, ACCESSORY_OTHER, true, "data cable, RTS high");
	check_uart("0010", true, ACCESSORY_OTHER, true, "data cable, RTS high, RX low");
	check_uart("0T00", true, ACCESSORY_HEADSET, false, "stereo headset, button");
	check_uart("000T", true, ACCESSORY_OTHER, false, "TTY");
	check_uart("1110", true, ACCESSORY_OTHER, false, "ATC device");
	check_uart("1111", true, ACCESSORY_OTHER, true, "unknown cable, RX driven high");
	check_uart("0111", true, ACCESSORY_OTHER, false, "unknown accessory, RX low");
	check_uart("TT01", true, ACCESSORY_HEADSET, false, "mono headset");
	check_receiving("1000", "0000", "0011", "data cable");
	check_receiving("1011", "0011", "0011", "boot box");
	check_receiving("1111", "0111", "0011", "unknown cable");
	check_usb("1111", true, ACCESSORY_USB_UNKNOWN, "unknown cable");
	check_confirm("1111", false, 10, "unknown serial cable");
	plug("0011", false, 0);
	check_pins("0011", "0T01", "0T00", ACCESSORY_STEREO_HEADSET);
	check_pins("0011", "TT01", "TT00", ACCESSORY_MONO_HEADSET);
#endif

	accessory_keep_uart();
#if FW89_IMAGE_HAS_S75
	plug("T10T", false, 0);
#else
	plug("0T01", false, 0);
#endif
	expect(connected && tx_config == UART_TX && accessory_detect() == ACCESSORY_HEADSET, "headset",
	        "the console's lines weren't kept");

	if (failures)
		fprintf(stderr, "test_accessory: %d check(s) failed\n", failures);
	else
		printf("test_accessory: all checks passed\n");
	return failures ? 1 : 0;
}
