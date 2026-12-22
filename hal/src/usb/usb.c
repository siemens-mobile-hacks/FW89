/* SPDX-License-Identifier: MIT */
/* PMB8876 device mode. See doc/hw/usb.md and the MIT pmb887x-dev lib/usb.c. */
#include <board.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/stm.h>
#include <platform/usb.h>
#include <peripheral/pmic/D1094XX.h>
#include <pmb887x.h>

/* Supply the BSP control endpoint with FW89's timer and register shim. */
#define MIN(a, b)     ((a) < (b) ? (a) : (b))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
typedef uint32_t stopwatch_t;
#define stopwatch_get           hal_stm_us
#define stopwatch_elapsed_ms(t) ((hal_stm_us() - (t)) / 1000)
#include <lib/usb-cdc-acm.c>

#define IN_SLOT  (CDC_DATA_IN_EP + 1)
#define OUT_SLOT (CDC_DATA_OUT_EP + 1)

static uint32_t saved_pin, saved_rx, saved_tx;
static uint32_t session;
static bool halted;
static uint32_t idle_since, initial_generation;
static unsigned checks;
static uint32_t started;
static unsigned ep0_out, ep0_in, events, lines, first_setup;
static bool tracing, configured;

static hal_sem_t control;

/* The BSP waits for the SET_ADDRESS status stage. Run it in the worker,
 * never in an ISR. The controller latches events until usb_cdc_poll(). */
static void control_irq(int irq, void *arg) {
	(void)arg;
	hal_irq_disable(irq);
	hal_sem_post(&control);
}

void usb_wait(void) {
	hal_irq_enable(VIC_USB_IRQ);
	hal_sem_timedwait(&control, 10);
	hal_irq_disable(VIC_USB_IRQ);
}

static void sample_bus(void) {
	unsigned status = USB_GLOBAL_INT_STATUS;
	if (first_setup == 0xffff && (status & USB_GLOBAL_INT_STATUS_EP0_OUT) &&
	    (USB_EP_CONFIG(EP0_OUT_SLOT) & USB_EP_CONFIG_SETUP))
		first_setup = (USB_SETUP_PACKET(0) << 8) | USB_SETUP_PACKET(1);
	ep0_out += !!(status & USB_GLOBAL_INT_STATUS_EP0_OUT);
	ep0_in += !!(status & USB_GLOBAL_INT_STATUS_EP0_IN);
	events |= USB_EVENT_INT_STATUS;
	lines |= 1u << ((USB_PHY_CONTROL & USB_PHY_CONTROL_LINE_STATE) >> USB_PHY_CONTROL_LINE_STATE_SHIFT);
}

static void report_bus(const char *stage) {
	static const char *const states[] = {"SE0", "J", "K", "SE1"};
	unsigned phy = USB_PHY_CONTROL;
	unsigned line = (phy & USB_PHY_CONTROL_LINE_STATE) >> USB_PHY_CONTROL_LINE_STATE_SHIFT;
	hal_log(HAL_LOG_INFO, "usb: %s ms=%u line=%s seen=%x phy=%x events=%x ep0=%u/%u setup=%04x addr=%x frame=%x",
	        stage, (unsigned)stopwatch_elapsed_ms(started), states[line], lines, phy, events,
	        ep0_out, ep0_in, first_setup, (unsigned)USB_DEVICE_ADDRESS, (unsigned)USB_FRAME_NUMBER);
}

/* S75 connector X1504 shares D+ with console TX. Release the UART for
 * the entire disconnect interval, including the time before reset. */
static void s75_release_uart(void) {
	hal_gpio_config(FW89_GPIO_AC_RX, HAL_GPIO_MANUAL | HAL_GPIO_ENAQ);
	hal_gpio_config(FW89_GPIO_AC_TX, HAL_GPIO_MANUAL);
	hal_gpio_config(FW89_GPIO_SERIAL_EN, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT | HAL_GPIO_HIGH);
}

static void enable_phy(void) {
	hal_gpio_config(FW89_GPIO_SERIAL_EN, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT);
	USB_CFG = USB_CFG_PHY_ENABLE | USB_CFG_DRIVE_ENABLE;
}

bool usb_device_init(void) {
	bool s75 = fw89_board_is(FW89_PHONE_S75);
	if (s75) {
		s75_release_uart();
		hal_msleep(90);
	}
	SCU_RST_REQ |= SCU_RST_REQ_USB;
	SCU_RST_REQ &= ~SCU_RST_REQ_USB;
	USB_CLC = 1 << MOD_CLC_RMC_SHIFT;
	if (s75) {
		/* S75v40 A02243B8–A02243D8, also seen on v52 (doc/hw/usb.md). */
		enable_phy();
	} else {
		USB_CONTROL = 0;
		USB_CFG = USB_CFG_DRIVE_ENABLE;
		hal_msleep(90);
	}
	USB_CONTROL = USB_CONTROL_ENABLE;
	if (s75)
		USB_DEVICE_ADDRESS = 0;
	return true;
}

/* The BSP calls this after preparing EP0. Stock S75 asserts USBHS1 last. */
bool usb_device_attach(void) {
	if (hal_pmic_usb(true) < 0)
		return false;
	if (!fw89_board_is(FW89_PHONE_S75))
		enable_phy();
	return true;
}

void usb_stop(void) {
	hal_irq_disable(VIC_USB_IRQ);
	hal_sem_destroy(&control);
	if (tracing && !configured)
		report_bus("unconfigured detach");
	tracing = false;
	USB_GLOBAL_INT_ENABLE = 0;
	if (hal_pmic_usb(false) < 0)
		hal_log(HAL_LOG_ERR, "usb: failed to restore supply");
	USB_CFG = 0;
	USB_CONTROL = 0;
	if (fw89_board_is(FW89_PHONE_S75)) {
		hal_gpio_config(FW89_GPIO_AC_RX, saved_rx);
		hal_gpio_config(FW89_GPIO_AC_TX, saved_tx);
	}
	hal_gpio_config(FW89_GPIO_SERIAL_EN, saved_pin);
}

bool usb_start(unsigned units) {
	static const struct usb_identity identity = {.manufacturer = "FW89", .product = "FW89 Storage"};
	/* Ensure the external pull-up is off for the BSP's disconnect interval. */
	if (hal_pmic_usb(false) < 0)
		return false;
	hal_irq_disable(VIC_USB_IRQ);
	if (hal_irq_attach(VIC_USB_IRQ, control_irq, NULL) < 0)
		return false;
	hal_irq_set_prio(VIC_USB_IRQ, HAL_IRQ_PRIO_DEFAULT);
	hal_sem_init(&control, 0);
	saved_pin = hal_gpio_get_config(FW89_GPIO_SERIAL_EN);
	if (fw89_board_is(FW89_PHONE_S75)) {
		saved_rx = hal_gpio_get_config(FW89_GPIO_AC_RX);
		saved_tx = hal_gpio_get_config(FW89_GPIO_AC_TX);
	}
	hal_msleep(1);
	usb_set_identity(&identity);
	if (usb_msc_start(units - 1)) {
		started = idle_since = hal_stm_us();
		ep0_out = ep0_in = events = lines = 0;
		first_setup = 0xffff;
		configured = false;
		tracing = true;
		hal_log(HAL_LOG_INFO, "usb: clock osc=%x con0=%x con2=%x con3=%x clc=%x ctrl=%x cfg=%x",
		        (unsigned)CGU_OSC, (unsigned)CGU_CON0, (unsigned)CGU_CON2, (unsigned)CGU_CON3,
		        (unsigned)USB_CLC, (unsigned)USB_CONTROL, (unsigned)USB_CFG);
		hal_log(HAL_LOG_INFO, "usb: serial=%x->%x rx=%x tx=%x cts=%x rts=%x dcd=%x",
		        (unsigned)saved_pin, (unsigned)hal_gpio_get_config(FW89_GPIO_SERIAL_EN),
		        (unsigned)hal_gpio_get_config(FW89_GPIO_AC_RX), (unsigned)hal_gpio_get_config(FW89_GPIO_AC_TX),
		        (unsigned)hal_gpio_get_config(FW89_GPIO_AC_CTS), (unsigned)hal_gpio_get_config(FW89_GPIO_AC_RTS),
		        (unsigned)hal_gpio_get_config(FW89_GPIO_AC_DCD));
		initial_generation = usb.generation;
		checks = 0;
		return true;
	}
	usb_stop();
	return false;
}

static bool control_pending(void) {
	return (USB_GLOBAL_INT_STATUS & (USB_GLOBAL_INT_STATUS_EVENT |
	        USB_GLOBAL_INT_STATUS_EP0_IN | USB_GLOBAL_INT_STATUS_EP0_OUT)) != 0;
}

static bool retry_attach(void) {
	if (hal_pmic_usb(false) < 0)
		return false;
	USB_CFG = 0;
	bool s75 = fw89_board_is(FW89_PHONE_S75);
	if (s75)
		s75_release_uart();
	hal_msleep(90);
	if (!s75)
		return usb_device_attach();

	/* Let USBHS1 settle before sampling the connector through Z1501.
	 * Then isolate the UART and sample the PHY without its output driver. */
	unsigned tx = hal_gpio_read(FW89_GPIO_AC_TX);
	unsigned rx = hal_gpio_read(FW89_GPIO_AC_RX);
	bool ok = hal_pmic_usb(true) == 0;
	hal_msleep(2);
	unsigned tx_on = hal_gpio_read(FW89_GPIO_AC_TX);
	unsigned rx_on = hal_gpio_read(FW89_GPIO_AC_RX);
	hal_gpio_config(FW89_GPIO_SERIAL_EN, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT);
	USB_CFG = USB_CFG_PHY_ENABLE;
	hal_msleep(1);
	unsigned passive = USB_PHY_CONTROL;
	USB_CFG = USB_CFG_PHY_ENABLE | USB_CFG_DRIVE_ENABLE;
	hal_log(HAL_LOG_INFO, "usb: sense tx=%u->%u rx=%u->%u supply_ok=%u passive=%x",
	        tx, tx_on, rx, rx_on, (unsigned)ok, passive);
	uint8_t supply, reg_d, power;
	if (!hal_pmic_read(D1094XX_SUPPLY_ENABLE_1, &supply) &&
	        !hal_pmic_read(0x0D, &reg_d) && !hal_pmic_read(D1094XX_POWER, &power))
		hal_log(HAL_LOG_INFO, "usb: pmic 06=%02x 0d=%02x 0e=%02x", supply, reg_d, power);
	return ok;
}

bool usb_configured(void) {
	if (checks < 2)
		sample_bus();
	if (checks < 2 && control_pending())
		idle_since = hal_stm_us();
	struct usb_cdc_status state = usb_cdc_poll();
	if (session != state.generation) {
		session = state.generation;
		idle_since = hal_stm_us();
		halted = false;
	}
	if (state.configured && !configured) {
		configured = true;
		checks = 2;
		report_bus("configured");
	}
	if (checks < 2 && stopwatch_elapsed_ms(idle_since) >= 3000) {
		report_bus("idle");
		uint8_t supply = 0;
		int rc = hal_pmic_read(D1094XX_SUPPLY_ENABLE_2, &supply);
		unsigned addr = USB_DEVICE_ADDRESS & USB_DEVICE_ADDRESS_ADDRESS;
		hal_log(HAL_LOG_INFO, "usb: waiting resets=%u addr=%u supply=%02x read=%d pin=%lx cfg=%lx",
		        (unsigned)(state.generation - initial_generation), addr, supply, rc,
		        (unsigned long)hal_gpio_get_config(FW89_GPIO_SERIAL_EN), (unsigned long)USB_CFG);
		/* Reset alone does not imply a host. Retry once after three quiet
		 * seconds at address zero, never after a configured session. */
		if (!checks && !addr && first_setup == 0xffff &&
		        !(USB_DEVICE_ADDRESS & USB_DEVICE_ADDRESS_ADDRESS) && !control_pending()) {
			hal_log(HAL_LOG_INFO, "usb: retry attach");
			if (!retry_attach())
				hal_log(HAL_LOG_ERR, "usb: retry failed");
		}
		checks++;
		idle_since = hal_stm_us();
	}
	return state.configured;
}

static bool current(void) {
	struct usb_cdc_status state = usb_cdc_poll();
	return state.configured && state.generation == session;
}

void usb_stall(void) {
	if (current()) {
		halted = true;
		USB_EP_CONFIG(IN_SLOT) |= USB_EP_CONFIG_STALL;
		USB_EP_CONFIG(OUT_SLOT) |= USB_EP_CONFIG_STALL;
	}
}

static unsigned available(void) {
	return usb_slot_get_count(OUT_SLOT);
}

static void drain(uint8_t *p, unsigned size) {
	while (size--)
		*p++ = USB_EP_DATA(OUT_SLOT);
	USB_EP_DONE_INT_STATUS_LOW = BIT(CDC_DATA_OUT_EP);
	USB_EP_READY_INT_STATUS_LOW = BIT(CDC_DATA_OUT_EP);
	USB_EP_CONFIG(OUT_SLOT) &= ~(USB_EP_CONFIG_ZLP | USB_EP_CONFIG_NAK);
	USB_EP_CONTROL(OUT_SLOT) |= USB_EP_CONTROL_ARM;
}

int usb_command(void *data, unsigned capacity) {
	if (halted || !current())
		return 0;
	unsigned n = available();
	if (!n && !(USB_EP_CONFIG(OUT_SLOT) & USB_EP_CONFIG_ZLP))
		return 0;
	if (!n || n > capacity)
		return -1;
	drain(data, n);
	return (int)n;
}

bool usb_receive(void *data, unsigned size) {
	uint8_t *p = data;
	while (size) {
		uint32_t start = hal_stm_us();
		unsigned n;
		do {
			if (!current() || hal_stm_us() - start > 2000000)
				return false;
			n = available();
		} while (!n);
		if (n > size)
			return false;
		drain(p, n);
		p += n;
		size -= n;
	}
	return true;
}

static bool sent(bool short_packet) {
	if (short_packet)
		return USB_EP_DONE_INT_STATUS_LOW & BIT(CDC_DATA_IN_EP);
	return usb_slot_get_count(IN_SLOT) == CDC_DATA_SIZE;
}

bool usb_send(const void *data, unsigned size) {
	const uint8_t *p = data;
	do {
		if (!current())
			return false;
		unsigned n = MIN(size, CDC_DATA_SIZE);
		/* A full FIFO can transmit immediately. Finish any read-modify-write
		 * of CONFIG before that can change the hardware data toggle. */
		USB_EP_CONTROL(IN_SLOT) &= ~USB_EP_CONTROL_COMMIT;
		uint32_t cfg = USB_EP_CONFIG(IN_SLOT) & ~(USB_EP_CONFIG_ZLP | USB_EP_CONFIG_NAK);
		USB_EP_CONFIG(IN_SLOT) = n ? cfg : cfg | USB_EP_CONFIG_ZLP;
		USB_EP_DONE_INT_STATUS_LOW = BIT(CDC_DATA_IN_EP);
		USB_EP_READY_INT_STATUS_LOW = BIT(CDC_DATA_IN_EP);
		for (unsigned i = 0; i < n; ++i)
			USB_EP_DATA(IN_SLOT) = *p++;
		/* COMMIT terminates a short packet. At 64 bytes it would queue
		 * an extra ZLP, ending a multi-packet read after its first packet. */
		if (n < CDC_DATA_SIZE)
			USB_EP_CONTROL(IN_SLOT) |= USB_EP_CONTROL_COMMIT;
		uint32_t start = hal_stm_us();
		while (!sent(n < CDC_DATA_SIZE)) {
			if (!current() || hal_stm_us() - start > 2000000)
				return false;
		}
		size -= n;
	} while (size);
	return true;
}
