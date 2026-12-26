/* SPDX-License-Identifier: MIT */
/* platform/accessory's line codes for this board (doc/hw/accessory.md facts 2-4, 8-11), with AC_TX
 * high (a phone's idle UART) and low (the emulator, doc/emu-gaps). */
#include <stdbool.h>
#include <stdio.h>

#include <board.h>
#include <hal/gpio.h>
#include <platform/accessory.h>

static bool pins[HAL_GPIO_PINS];
static int failures;

bool hal_gpio_read(unsigned int pin) {
	return pin < HAL_GPIO_PINS && pins[pin];
}

void hal_gpio_config(unsigned int pin, uint32_t config) {
	(void)pin;
	(void)config;
}

/* rx, cts, rts, dcd: '0', '1' or 'T' (follows AC_TX). */
static void set(const char *code, bool tx) {
	const unsigned int lines[4] = {
	        FW89_GPIO_AC_RX, FW89_GPIO_AC_CTS, FW89_GPIO_AC_RTS, FW89_GPIO_AC_DCD};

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

enum { GONE = ACCESSORY_HEADSET_GONE, IN = ACCESSORY_HEADSET_IN, PRESSED = ACCESSORY_HEADSET_PRESSED };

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

/* The SCCU sleep's cable veto (D86): the UART peers only. */
static void check_uart(const char *code, bool tx, enum accessory_kind kind, bool want, const char *what) {
	check(code, tx, kind, what);
	if (accessory_uart_peer() != want) {
		fprintf(stderr, "%s (%s, TX %d): UART peer %d, expected %d\n", what, code, tx, !want, want);
		failures++;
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
	check("1000", true, ACCESSORY_OTHER, "data cable");
	check("010T", true, ACCESSORY_OTHER, "desktop charger");
	check_uart("0111", true, ACCESSORY_NONE, false, "none");
	check_uart("1000", true, ACCESSORY_OTHER, true, "data cable");
	check_uart("0000", true, ACCESSORY_OTHER, true, "USB cable");
	check_uart("1111", true, ACCESSORY_OTHER, true, "boot box");
	check_uart("010T", true, ACCESSORY_OTHER, false, "desktop charger");
	/* Stock code 77 requires four low inputs, independent of the console TX level. */
	for (unsigned levels = 0; levels < 32; ++levels) {
		pins[FW89_GPIO_AC_RX] = levels & ACCESSORY_RX;
		pins[FW89_GPIO_AC_CTS] = levels & ACCESSORY_CTS;
		pins[FW89_GPIO_AC_RTS] = levels & ACCESSORY_RTS;
		pins[FW89_GPIO_AC_DCD] = levels & ACCESSORY_DCD;
		pins[FW89_GPIO_AC_TX] = levels & ACCESSORY_TX;
		enum accessory_usb_path want = (levels & ~ACCESSORY_TX) ? ACCESSORY_USB_WAIT : ACCESSORY_USB_CANDIDATE;
		if (accessory_usb_sample() != want) {
			fprintf(stderr, "S75 USB detection failed for levels %x\n", levels);
			failures++;
		}
	}
	/* With TX low the headsets read as the charger and the USB cable. */
	check("T10T", false, ACCESSORY_OTHER, "stereo headset");
	check("T0T0", false, ACCESSORY_OTHER, "mono headset");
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
	check("TT0T", false, ACCESSORY_OTHER, "music cable (reads as the USB cable)");
	check("1000", false, ACCESSORY_OTHER, "data cable");
	check("000T", true, ACCESSORY_OTHER, "TTY");
	check("1110", true, ACCESSORY_OTHER, "ATC device");
	check_uart("0011", true, ACCESSORY_NONE, false, "none");
	check_uart("1000", true, ACCESSORY_OTHER, true, "data cable");
	check_uart("T000", true, ACCESSORY_OTHER, true, "USB cable");
	if (accessory_usb_sample() != ACCESSORY_USB_DEDICATED) {
		fprintf(stderr, "EL71 RX must not gate USB on the handshake pins\n");
		failures++;
	}
	check_uart("1011", true, ACCESSORY_OTHER, true, "boot box");
	check_uart("1001", true, ACCESSORY_OTHER, true, "boot box, RTS low");
	check_uart("1010", true, ACCESSORY_OTHER, true, "data cable, RTS high");
	check_uart("0010", true, ACCESSORY_OTHER, true, "data cable, RTS high, RX low");
	check_uart("0T00", true, ACCESSORY_HEADSET, false, "stereo headset, button");
	check_uart("000T", true, ACCESSORY_OTHER, false, "TTY");
	check_uart("1110", true, ACCESSORY_OTHER, false, "ATC device");
#endif

	if (failures)
		fprintf(stderr, "test_accessory: %d check(s) failed\n", failures);
	else
		printf("test_accessory: all checks passed\n");
	return failures ? 1 : 0;
}
