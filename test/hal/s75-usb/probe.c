// SPDX-License-Identifier: MIT
/* Internal RAM diagnostic. The S75 connector is shared between USART0 and USB. */
#include <pmb887x.h>
#include <cgu/clock.h>
#include <gen/peripheral/pmic/D1094XX.h>
#include <printf/printf.h>
#include <usb-cdc-acm.h>

#define SUPPLY D1094XX_SUPPLY_ENABLE_2
#define PULLUP D1094XX_SUPPLY_ENABLE_2_USBHS1_EN
#define SECONDS 16
#define SELF_TEST_SECONDS 6

static int pmic_read(uint8_t reg) {
	uint8_t value;
	return i2c_smbus_read_byte(D1094XX_I2C_ADDR, reg, &value) ? value : -1;
}

/* Do not route the diagnostic console through the USB stack under test. */
static void checkpoint(const char *line) {
	usart_print(USART0, line);
	stopwatch_msleep_wd(30);
}

/* Keep TX high impedance until the PC has switched back to the UART cable. */
static bool return_report(const char *report, bool test) {
	GPIO_PIN(GPIO_USART0_TXD) = GPIO_PS_MANUAL | GPIO_DIR_IN;
	GPIO_PIN(GPIO_SERIAL_EN) = GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_HIGH;
	USART_RXFCON(USART0) = USART_RXFCON_RXFEN | USART_RXFCON_RXFFLU;
	const char request[] = "S75?";
	unsigned pos = 0;
	stopwatch_t start = stopwatch_get();
	while (stopwatch_elapsed_s(start) < (test ? 8u : 45u)) {
		wdt_serve();
		if (!usart_get_rx_fifo_level(USART0))
			continue;
		uint8_t c = USART_RXB(USART0);
		pos = c == request[pos] ? pos + 1 : (c == request[0]);
		if (pos == sizeof(request) - 1) {
			GPIO_PIN(GPIO_USART0_TXD) = GPIO_OS_ALT0 | GPIO_PS_ALT | GPIO_DIR_IN;
			for (unsigned i = 0; i < (test ? 1u : 3u); ++i) {
				checkpoint(report);
				stopwatch_msleep_wd(200);
			}
			return true;
		}
	}
	return false;
}

static bool observe(int before, bool test);

int main(void) {
	usart_print(USART0, "\nS75: entered RAM\n");
	wdt_init();
	stopwatch_msleep_wd(150);
	checkpoint("S75: starting PLL\n");
	/* Same clock selection as examples/usb-cdc-acm/main.c. */
	cgu_pll_set(7, 1);
	cgu_phases_enable(CGU_PHASE4);
	cgu_phase_set_divider(4, 4, 2);
	CGU_CON2 = (CGU_CON2 & ~CGU_CON2_CLK48M_CLKSEL) | CGU_CON2_CLK48M_CLKSEL_PHASE4;
	CGU_CON3 = (CGU_CON3 & ~CGU_CON3_CLK48M_CLKDIV) | CGU_CON3_CLK48M_CLKDIV_DIV1;
	checkpoint("S75: PLL locked, reading PMIC\n");
	i2c_init();
	int before = pmic_read(SUPPLY);
	if (before < 0) {
		checkpoint("S75: PMIC read failed\n");
		return 1;
	}

	char message[80];
	snprintf(message, sizeof(message), "S75: PMIC 07=%02x, keep UART connected\n", (unsigned)before);
	checkpoint(message);
	/* Verify the whole path including the UART return before asking for a swap. */
	if (!observe(before, true))
		return 1;
	checkpoint("S75: starting cable test\n");
	return observe(before, false) ? 0 : 1;
}

static bool observe(int before, bool test) {
	/* No serial output until the external switch is back in UART mode. */
	bool started = usb_cdc_start();
	int supply = pmic_read(SUPPLY);
	unsigned events = 0, setup = 0xffff, addr = 0, configured = 0;
	unsigned cfg = USB_CFG, pin = GPIO_PIN(GPIO_SERIAL_EN);
	char power[SECONDS + 1] = {0}, lines[SECONDS + 1] = {0};
	unsigned sec = 0, seen = 0;
	stopwatch_t first = stopwatch_get();
	while (started && sec < (test ? SELF_TEST_SECONDS : SECONDS)) {
		wdt_serve();
		seen |= 1u << ((USB_PHY_CONTROL & USB_PHY_CONTROL_LINE_STATE) >> USB_PHY_CONTROL_LINE_STATE_SHIFT);
		events |= USB_EVENT_INT_STATUS;
		if (setup == 0xffff && (USB_GLOBAL_INT_STATUS & USB_GLOBAL_INT_STATUS_EP0_OUT) &&
		    (USB_EP_CONFIG(0) & USB_EP_CONFIG_SETUP))
			setup = (USB_SETUP_PACKET(0) << 8) | USB_SETUP_PACKET(1);
		configured |= usb_cdc_poll().configured;
		addr |= USB_DEVICE_ADDRESS & USB_DEVICE_ADDRESS_ADDRESS;
		if (stopwatch_elapsed_s(first) <= sec)
			continue;
		int status = pmic_read(D1094XX_IRQ_STATUS_2);
		power[sec] = status < 0 ? '?' : (status & D1094XX_IRQ_STATUS_2_USB_PRESENT) ? '1' : '0';
		lines[sec++] = "0123456789abcdef"[seen];
		seen = 0;
	}
	USB_CFG = 0;
	USB_CONTROL = 0;
	bool off = i2c_smbus_write_byte(D1094XX_I2C_ADDR, SUPPLY, before & ~PULLUP) &&
	           pmic_read(SUPPLY) == (before & ~PULLUP);
	char report[256];
	snprintf(report, sizeof(report),
	         "\nS75 %s start=%u supply=%d cfg=%x pin=%x power=%s lines=%s events=%x reset=%u "
	         "setup=%04x addressed=%u configured=%u detach=%u\n",
	         test ? "SELF" : "RESULT", (unsigned)started, supply, cfg, pin, power, lines, events,
	         !!(events & USB_EVENT_INT_STATUS_RESET), setup, !!addr, configured, (unsigned)off);
	return return_report(report, test) && started && supply == (before | PULLUP) && off;
}
