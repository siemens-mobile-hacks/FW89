/* SPDX-License-Identifier: MIT */
/* PMB8876 and PMB8875 device mode. See doc/hw/usb.md and the MIT pmb887x-dev lib/usb.c. */
#include <stdio.h>

#include <board.h>
#ifdef FW89_BOARD_CPU_PMB8875
#define FW89_REGS_PMB8875
#endif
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

/* The S75's and every SGOLD phone's stock park the UART's pins and signal on DCD before the switch
 * opens (doc/hw/usb.md, "Connector order" and "SGOLD phones"); the EL71's doesn't. The values are the
 * stocks'. */
#ifdef FW89_BOARD_CPU_PMB8875
#define PARKS_UART  true
#define DCD_FIRST   true /* before the clock and the reset; the S75's stock after them */
#define PARKED      HAL_GPIO_MANUAL
#define PARKED_TX   (HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT | HAL_GPIO_HIGH)
#define PHY_ON      USB_CFG_PHY_ENABLE
#else
#define PARKS_UART  fw89_board_is(FW89_PHONE_S75)
#define DCD_FIRST   false
#define PARKED      (HAL_GPIO_MANUAL | HAL_GPIO_ENAQ)
#define PARKED_TX   HAL_GPIO_MANUAL
#define PHY_ON      (USB_CFG_PHY_ENABLE | USB_CFG_DRIVE_ENABLE)
#endif

static uint32_t saved_pin;
static const unsigned serial_pins[] = {
        FW89_GPIO_AC_CTS, FW89_GPIO_AC_DCD, FW89_GPIO_AC_RTS, FW89_GPIO_AC_RX, FW89_GPIO_AC_TX};
static uint32_t saved_serial[ARRAY_SIZE(serial_pins)];
static uint32_t session;
static bool halted, adb_mode;
enum { ADB_IN = 3, ADB_OUT = 4 };
static bool composite;
static struct {
	struct usb_configuration_descriptor configuration;
	struct usb_interface_descriptor disk;
	struct usb_endpoint_descriptor out, in;
	struct usb_interface_descriptor adb;
	struct usb_endpoint_descriptor adb_out, adb_in;
} __attribute__((packed)) usb_config;
_Static_assert(sizeof(usb_config) == 55, "USB composite descriptor");
static uint32_t idle_since, initial_generation;
static unsigned checks;
static uint32_t started;
static unsigned ep0_out, ep0_in, events, lines, first_setup;
static bool tracing, configured;
static bool suspended;        /* by the PC */
static bool selected, let_go; /* the last poll's configuration; whether the host dropped it itself */
/* The line's changes from just before the pull-up request to configuration or detach. */
static struct {
	uint32_t ms;
	uint8_t line;
} changes[8];
static unsigned change_count;
static uint8_t last_line;
static int reset_ms, setup_ms;
static const char *const line_names[] = {"SE0", "J", "K", "SE1"};

static hal_sem_t control;

/* The BSP waits for the SET_ADDRESS status stage. Run it in the worker,
 * never in an ISR. The controller latches events until poll_device(). */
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

static void sample_line(void) {
	unsigned line = (USB_PHY_CONTROL & USB_PHY_CONTROL_LINE_STATE) >> USB_PHY_CONTROL_LINE_STATE_SHIFT;
	lines |= 1u << line;
	if (change_count && line == last_line)
		return;
	if (change_count < ARRAY_SIZE(changes)) {
		changes[change_count].ms = stopwatch_elapsed_ms(started);
		changes[change_count].line = line;
	}
	change_count++;
	last_line = line;
}

static void sample_bus(void) {
	unsigned status = USB_GLOBAL_INT_STATUS;
	if (first_setup == 0xffff && (status & USB_GLOBAL_INT_STATUS_EP0_OUT) &&
	    (USB_EP_CONFIG(EP0_OUT_SLOT) & USB_EP_CONFIG_SETUP))
		first_setup = (USB_SETUP_PACKET(0) << 8) | USB_SETUP_PACKET(1);
	if (setup_ms < 0 && first_setup != 0xffff)
		setup_ms = stopwatch_elapsed_ms(started);
	ep0_out += !!(status & USB_GLOBAL_INT_STATUS_EP0_OUT);
	ep0_in += !!(status & USB_GLOBAL_INT_STATUS_EP0_IN);
	events |= USB_EVENT_INT_STATUS;
	if (reset_ms < 0 && (events & USB_EVENT_INT_STATUS_RESET))
		reset_ms = stopwatch_elapsed_ms(started);
	sample_line();
}

static void report_bus(const char *stage) {
	unsigned phy = USB_PHY_CONTROL;
	unsigned line = (phy & USB_PHY_CONTROL_LINE_STATE) >> USB_PHY_CONTROL_LINE_STATE_SHIFT;
	hal_log(HAL_LOG_INFO, "usb: %s ms=%u line=%s seen=%x phy=%x events=%x ep0=%u/%u setup=%04x addr=%x frame=%x",
	        stage, (unsigned)stopwatch_elapsed_ms(started), line_names[line], lines, phy, events,
	        ep0_out, ep0_in, first_setup, (unsigned)USB_DEVICE_ADDRESS, (unsigned)USB_FRAME_NUMBER);
}

/* Call before the supply changes: the readback tells whether the pull-up stayed requested. */
static void report_history(void) {
	char text[96];
	unsigned used = 0, kept = MIN(change_count, ARRAY_SIZE(changes));
	uint8_t supply = 0;
	int rc = hal_pmic_read(D1094XX_SUPPLY_ENABLE_2, &supply);
	text[0] = 0;
	for (unsigned i = 0; i < kept && used < sizeof(text); i++)
		used += snprintf(text + used, sizeof(text) - used, " %u:%s", (unsigned)changes[i].ms,
		                 line_names[changes[i].line]);
	hal_log(HAL_LOG_INFO, "usb: history%s changes=%u reset=%d setup=%d supply=%02x read=%d", text,
	        change_count, reset_ms, setup_ms, supply, rc);
}

/* S75v40 A01CBEC4, A01CBBEC; CX75v25 A0A93C34, A0A939B4. DCD goes low here and high right before the
 * switch, as the stock's DCA-540 driver has it (doc/hw/usb.md). Never drive a UART character into D+
 * during USB. */
static void release_uart(void) {
	for (unsigned i = 0; i < ARRAY_SIZE(serial_pins); i++)
		saved_serial[i] = hal_gpio_get_config(serial_pins[i]);
	hal_gpio_config(FW89_GPIO_AC_CTS, PARKED);
	hal_gpio_config(FW89_GPIO_AC_DCD, PARKED);
	hal_gpio_config(FW89_GPIO_AC_RTS, PARKED);
	hal_gpio_config(FW89_GPIO_AC_RX, PARKED);
	hal_gpio_config(FW89_GPIO_AC_TX, PARKED_TX);
	hal_gpio_config(FW89_GPIO_SERIAL_EN, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT | HAL_GPIO_HIGH);
	hal_msleep(5);
	hal_gpio_config(FW89_GPIO_AC_RTS, HAL_GPIO_IN_ALT(2));
	hal_gpio_config(FW89_GPIO_AC_DCD, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT);
	hal_msleep(5);
}

static void enable_phy(void) {
	hal_gpio_config(FW89_GPIO_SERIAL_EN, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT);
	USB_CFG = PHY_ON;
}

/* The PMB8875's 48 MHz: 104 MHz * 12 / (4 * 6 + 2) from phase shifter 4, which nothing else in FW89
 * uses there (CX75v25 A02108CC to A02109C4). The SGOLD2 phones' cards share theirs: hal_mmci_usb_clock(). */
static void clock48(bool on) {
#ifdef FW89_BOARD_CPU_PMB8875
	hal_irqstate_t state = hal_irq_save();
	if (on) {
		CGU_CON0 = (CGU_CON0 & ~CGU_CON0_PHASE4_CONFIG) |
		           (4u << CGU_CON0_PHASE4_K1_SHIFT) | (2u << CGU_CON0_PHASE4_K2_SHIFT);
		CGU_OSC |= CGU_OSC_PHASE4_POWER_UP;
		CGU_OSC |= CGU_OSC_PHASE4_BYPASS_N;
		/* The stock's next access to the clock comes 6 us later. */
		for (uint32_t t = hal_stm_us(); hal_stm_us() - t < 7;)
			;
		CGU_CON2 = (CGU_CON2 & ~CGU_CON2_CLK48M_CLKSEL) | CGU_CON2_CLK48M_CLKSEL_PHASE4;
	} else {
		CGU_CON2 = (CGU_CON2 & ~CGU_CON2_CLK48M_CLKSEL) | CGU_CON2_CLK48M_CLKSEL_DISABLE;
		CGU_OSC &= ~(CGU_OSC_PHASE4_POWER_UP | CGU_OSC_PHASE4_BYPASS_N);
	}
	hal_irq_restore(state);
#else
	(void)on;
#endif
}

bool usb_device_init(void) {
	bool parks = PARKS_UART;
	if (parks)
		release_uart();
	if (parks && DCD_FIRST)
		hal_gpio_config(FW89_GPIO_AC_DCD, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT | HAL_GPIO_HIGH);
	clock48(true);
	SCU_RST_REQ |= SCU_RST_REQ_USB;
	SCU_RST_REQ &= ~SCU_RST_REQ_USB;
	USB_CLC = 1 << MOD_CLC_RMC_SHIFT;
	if (parks && !DCD_FIRST)
		hal_gpio_config(FW89_GPIO_AC_DCD, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT | HAL_GPIO_HIGH);
	enable_phy();
	USB_CONTROL = USB_CONTROL_ENABLE;
	USB_DEVICE_ADDRESS = 0;
	return true;
}

/* The BSP calls this after preparing EP0. The stock asserts USBHS1 last, when the serial switch is
 * already open: D+ must not pull at the serial lines (doc/hw/usb.md, "Connector order"). */
bool usb_device_attach(void) {
	if (!tracing) {
		started = hal_stm_us();
		sample_line();
	}
	if (hal_pmic_usb(true) < 0)
		return false;
	/* A PC has seen the pull-up for under 1 ms. A host's reset comes 100 ms later at the earliest. */
	for (uint32_t t = hal_stm_us(); !tracing && hal_stm_us() - t < 2000;)
		sample_line();
	return true;
}

void usb_stop(void) {
	hal_irq_disable(VIC_USB_IRQ);
	hal_sem_destroy(&control);
	if (tracing && !configured) {
		report_bus("unconfigured detach");
		report_history();
	}
	tracing = false;
	USB_GLOBAL_INT_ENABLE = 0;
	if (hal_pmic_usb(false) < 0)
		hal_log(HAL_LOG_ERR, "usb: failed to restore supply");
	USB_CFG = 0;
	USB_CONTROL = 0;
	clock48(false);
	if (PARKS_UART)
		for (unsigned i = 0; i < ARRAY_SIZE(serial_pins); i++)
			hal_gpio_config(serial_pins[i], saved_serial[i]);
	hal_gpio_config(FW89_GPIO_SERIAL_EN, saved_pin);
}

bool usb_start(unsigned units, bool adb, const char *serial) {
	static struct usb_identity identity = {.manufacturer = "FW89", .product = "FW89 Storage"};
	identity.serial = serial;
	adb_mode = adb;
	composite = adb && units;
	identity.product = composite ? "FW89 Storage + ADB" : adb ? "FW89 ADB" : "FW89 Storage";
	if (adb) {
		usb_config.configuration = STORAGE.configuration;
		usb_config.disk = STORAGE.interface;
		usb_config.out = STORAGE.out;
		usb_config.in = STORAGE.in;
		struct usb_interface_descriptor debug = STORAGE.interface;
		debug.bInterfaceClass = 0xff;
		debug.bInterfaceSubClass = 0x42;
		debug.bInterfaceProtocol = 1;
		if (composite) {
			usb_config.configuration.wTotalLength = sizeof usb_config;
			usb_config.configuration.bNumInterfaces = 2;
			debug.bInterfaceNumber = 1;
			usb_config.adb = debug;
			usb_config.adb_out = STORAGE.out;
			usb_config.adb_in = STORAGE.in;
			usb_config.adb_out.bEndpointAddress = ADB_OUT;
			usb_config.adb_in.bEndpointAddress = USB_ENDPOINT_IN | ADB_IN;
		} else {
			usb_config.disk = debug;
		}
	}
	/* Ensure the external pull-up is off for the BSP's disconnect interval. */
	if (hal_pmic_usb(false) < 0)
		return false;
	hal_irq_disable(VIC_USB_IRQ);
	if (hal_irq_attach(VIC_USB_IRQ, control_irq, NULL) < 0)
		return false;
	hal_irq_set_prio(VIC_USB_IRQ, HAL_IRQ_PRIO_DEFAULT);
	hal_sem_init(&control, 0);
	saved_pin = hal_gpio_get_config(FW89_GPIO_SERIAL_EN);
	hal_msleep(1);
	usb_set_identity(&identity);
	ep0_out = ep0_in = events = lines = change_count = 0;
	first_setup = 0xffff;
	reset_ms = setup_ms = -1;
	configured = selected = let_go = suspended = false;
	if (usb_msc_start(units ? units - 1 : 0)) {
		/* Wake usb_wait for both full OUT packets (READY) and short
		 * ones (DONE), including the host's 24-byte ADB acknowledgments. */
		unsigned rx = adb ? BIT(composite ? ADB_OUT : CDC_DATA_OUT_EP) : 0;
		USB_EP_READY_INT_ENABLE_LOW = rx;
		USB_EP_DONE_INT_ENABLE_LOW = rx;
		if (adb) {
			USB_GLOBAL_INT_ENABLE |= USB_GLOBAL_INT_ENABLE_EP_READY_LOW;
			USB_EVENT_INT_ENABLE |= USB_EVENT_INT_ENABLE_EP_DONE_LOW;
		}
		/* A full-speed control packet can carry the entire two-interface descriptor. */
		if (composite) {
			usb.device.bMaxPacketSize0 = 64;
			usb_endpoint_set_fifo(0, EP0_FIFO_START, 2, 64);
		}
		idle_since = hal_stm_us();
		tracing = true;
		/* CGU_CON3 at F45000B4 aborts on PMB8875. */
		hal_log(HAL_LOG_INFO, "usb: clock osc=%x con0=%x con2=%x clc=%x ctrl=%x cfg=%x",
		        (unsigned)CGU_OSC, (unsigned)CGU_CON0, (unsigned)CGU_CON2,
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
	hal_msleep(90);
	enable_phy();
	return usb_device_attach();
}

/* The stock's steps (doc/hw/usb.md, "Suspend and resume"). The configuration, the address and the
 * endpoints stay: the PC goes on where it was. */
static void bus_suspend(void) {
	suspended = true;
	USB_EVENT_INT_ENABLE = USB_EVENT_INT_ENABLE_RESET | USB_EVENT_INT_ENABLE_SETUP | USB_EVENT_INT_ENABLE_RESUME;
	/* The transceiver off for 2.5 us or more would read as a bus reset. */
	hal_irqstate_t state = hal_irq_save();
	for (int i = 0; i < 2; i++) {
		USB_CFG = 0;
		USB_CFG = PHY_ON;
	}
	hal_irq_restore(state);
}

static void bus_active(void) {
	suspended = false;
	USB_EVENT_INT_ENABLE = USB_EVENT_INT_ENABLE_RESET | USB_EVENT_INT_ENABLE_SETUP |
	        USB_EVENT_INT_ENABLE_SUSPEND | (adb_mode ? USB_EVENT_INT_ENABLE_EP_DONE_LOW : 0);
}

/* The BSP's usb_cdc_poll() with suspend and resume. That one acknowledges every event it reads and
 * keeps only the reset, so the others can't be looked at beside it. */
static void control_out(void) {
	/* The BSP owns interface zero and the standard bulk pair. */
	if (adb_mode && (USB_EP_CONFIG(EP0_OUT_SLOT) & USB_EP_CONFIG_SETUP)) {
		uint8_t type = USB_SETUP_PACKET(0);
		bool config = type == 0x80 && USB_SETUP_PACKET(1) == 6 &&
		              USB_SETUP_PACKET(3) == USB_DT_CONFIGURATION;
		uint8_t request = USB_SETUP_PACKET(1), index = USB_SETUP_PACKET(4);
		bool extra = composite && (index == (USB_ENDPOINT_IN | ADB_IN) || index == ADB_OUT) &&
		        ((type == 0x82 && request == USB_REQ_GET_STATUS) ||
		                (type == 2 && (request == USB_REQ_CLEAR_FEATURE || request == USB_REQ_SET_FEATURE)));
		if (config || extra || ((type & USB_TYPE_MASK) == USB_TYPE_CLASS && !composite)) {
			unsigned requested = USB_SETUP_PACKET(6) | (USB_SETUP_PACKET(7) << 8);
			USB_EP_CONTROL(EP0_OUT_SLOT) |= USB_EP_CONTROL_FLUSH;
			USB_EP_CONFIG(EP0_OUT_SLOT) &= ~(USB_EP_CONFIG_NAK | USB_EP_CONFIG_STALL);
			USB_EP_CONTROL(EP0_IN_SLOT) |= USB_EP_CONTROL_FLUSH;
			USB_EP_CONFIG(EP0_IN_SLOT) &= ~(USB_EP_CONFIG_ZLP | USB_EP_CONFIG_STALL);
			usb.ep0_tx_active = false;
			usb.line_coding_pending = false;
			if (config) {
				usb_ep0_send(&usb_config, usb_config.configuration.wTotalLength, requested);
			} else if (extra && !USB_SETUP_PACKET(2) && !USB_SETUP_PACKET(3)) {
				unsigned slot = (index & 15) + 1;
				if (request == USB_REQ_GET_STATUS) {
					static const uint8_t flags[2][2] = {{0, 0}, {1, 0}};
					usb_ep0_send(flags[!!(USB_EP_CONFIG(slot) & USB_EP_CONFIG_STALL)], 2, requested);
				} else {
					if (request == USB_REQ_SET_FEATURE) {
						USB_EP_CONFIG(slot) |= USB_EP_CONFIG_STALL;
					} else {
						USB_EP_CONFIG(slot) = USB_EP_CONFIG_NAK |
						        (index == ADB_OUT ? USB_EP_CONFIG_TOGGLE : 0);
						USB_EP_CONTROL(slot) &= ~USB_EP_CONTROL_COMMIT;
						USB_EP_CONTROL(slot) |= USB_EP_CONTROL_FLUSH | USB_EP_CONTROL_ARM;
					}
					usb_ep0_ack();
				}
			} else {
				usb_ep0_stall();
			}
			return;
		}
	}
	bool configure = composite && (USB_EP_CONFIG(EP0_OUT_SLOT) & USB_EP_CONFIG_SETUP) &&
	        !USB_SETUP_PACKET(0) && USB_SETUP_PACKET(1) == USB_REQ_SET_CONFIGURATION &&
	        USB_SETUP_PACKET(2) == 1;
	usb_handle_ep0_out();
	if (configure && usb.configured) {
		USB_EP_ENABLE_LOW |= BIT(ADB_IN) | BIT(ADB_OUT);
		usb_endpoint_set_fifo(ADB_IN, 0x10, CDC_FIFO_SIZE_CODE, CDC_DATA_SIZE);
		usb_endpoint_set_fifo(ADB_OUT, 0x18, CDC_FIFO_SIZE_CODE, CDC_DATA_SIZE);
		usb_configure_in_endpoint(ADB_IN);
		usb_configure_out_endpoint(ADB_OUT);
	}
}

static struct usb_cdc_status poll_device(void) {
	uint32_t status = USB_GLOBAL_INT_STATUS;
	bool reset = false, was_suspended = suspended;

	/* The endpoint latch and FIFO stay intact until drain(). */
	if (status & USB_GLOBAL_INT_STATUS_EP_READY_LOW)
		USB_GLOBAL_INT_STATUS = USB_GLOBAL_INT_STATUS_EP_READY_LOW;
	if (status & USB_GLOBAL_INT_STATUS_EP0_OUT) {
		USB_GLOBAL_INT_STATUS = USB_GLOBAL_INT_STATUS_EP0_OUT;
		USB_EVENT_INT_STATUS = USB_EVENT_INT_STATUS_SETUP;
		if (suspended)
			bus_active();
		control_out();
	}
	if (status & USB_GLOBAL_INT_STATUS_EP0_IN) {
		USB_GLOBAL_INT_STATUS = USB_GLOBAL_INT_STATUS_EP0_IN;
		if (usb.ep0_tx_active)
			usb_ep0_write_chunk();
	}
	if (status & USB_GLOBAL_INT_STATUS_EVENT) {
		USB_GLOBAL_INT_STATUS = USB_GLOBAL_INT_STATUS_EVENT;
		uint32_t seen = USB_EVENT_INT_STATUS;
		USB_EVENT_INT_STATUS = seen;
		/* Until the first reset suspend isn't enabled: an idle line reads as suspended. */
		seen &= USB_EVENT_INT_ENABLE;
		reset = seen & USB_EVENT_INT_STATUS_RESET;
		if (reset) {
			usb_bus_reset();
			bus_active();
		} else if (seen & USB_EVENT_INT_STATUS_RESUME) {
			bus_active();
		} else if ((seen & USB_EVENT_INT_STATUS_SUSPEND) && (USB_PHY_CONTROL & USB_PHY_CONTROL_SUSPEND)) {
			bus_suspend();
		}
	}

	/* A bus reset also ends the configuration, but the host is about to choose one again. */
	if (usb.configured)
		let_go = false;
	else if (selected)
		let_go = !reset;
	selected = usb.configured;
	if (suspended != was_suspended && configured)
		hal_log(HAL_LOG_INFO, "usb: %s", suspended ? "suspended by the PC" : "in use again");
	return (struct usb_cdc_status) {.configured = usb.configured, .generation = usb.generation};
}

bool usb_configured(void) {
	if (!configured)
		sample_bus();
	if (checks < 2 && control_pending())
		idle_since = hal_stm_us();
	struct usb_cdc_status state = poll_device();
	if (session != state.generation) {
		session = state.generation;
		idle_since = hal_stm_us();
		halted = false;
	}
	if (state.configured && !configured) {
		configured = true;
		checks = 2;
		report_bus("configured");
		report_history();
	}
	if (checks < 2 && stopwatch_elapsed_ms(idle_since) >= 3000) {
		report_bus("idle");
		uint8_t supply = 0;
		int rc = hal_pmic_read(D1094XX_SUPPLY_ENABLE_2, &supply);
		unsigned addr = USB_DEVICE_ADDRESS & USB_DEVICE_ADDRESS_ADDRESS;
		hal_log(HAL_LOG_INFO, "usb: waiting resets=%u addr=%u supply=%02x read=%d pin=%lx cfg=%lx",
		        (unsigned)(state.generation - initial_generation), addr, supply, rc,
		        (unsigned long)hal_gpio_get_config(FW89_GPIO_SERIAL_EN), (unsigned long)USB_CFG);
		/* The stocks of these phones hold USBHS1 continuously while waiting for a host. */
		if (!PARKS_UART && !checks && !addr && first_setup == 0xffff &&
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

unsigned usb_session_id(void) {
	return session;
}

bool usb_deconfigured(void) {
	struct usb_cdc_status state = poll_device();
	return !state.configured && let_go;
}

static bool current(void) {
	struct usb_cdc_status state = poll_device();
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

static void drain(unsigned ep, uint8_t *p, unsigned size) {
	while (size--)
		*p++ = USB_EP_DATA((ep + 1));
	USB_EP_DONE_INT_STATUS_LOW = BIT(ep);
	USB_EP_READY_INT_STATUS_LOW = BIT(ep);
	USB_EP_CONFIG((ep + 1)) &= ~(USB_EP_CONFIG_ZLP | USB_EP_CONFIG_NAK);
	USB_EP_CONTROL((ep + 1)) |= USB_EP_CONTROL_ARM;
}

static int command(unsigned ep, bool debug, void *data, unsigned capacity) {
	if ((!debug && halted) || !current())
		return debug ? -1 : 0;
	unsigned n = usb_slot_get_count(ep + 1);
	if (!n && !(USB_EP_CONFIG((ep + 1)) & USB_EP_CONFIG_ZLP))
		return 0;
	if (!n && debug) {
		drain(ep, data, 0);
		return 0;
	}
	if (!n || n > capacity)
		return -1;
	drain(ep, data, n);
	return (int)n;
}

int usb_command(void *data, unsigned capacity) {
	return command(CDC_DATA_OUT_EP, false, data, capacity);
}

int usb_adb_read(void *data, unsigned capacity) {
	return command(composite ? ADB_OUT : CDC_DATA_OUT_EP, true, data, capacity);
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
		drain(CDC_DATA_OUT_EP, p, n);
		p += n;
		size -= n;
	}
	return true;
}

static bool sent(unsigned ep, bool short_packet) {
	if (short_packet)
		return USB_EP_DONE_INT_STATUS_LOW & BIT(ep);
	return usb_slot_get_count((ep + 1)) == CDC_DATA_SIZE;
}

static bool bulk_send(unsigned ep, const void *data, unsigned size) {
	const uint8_t *p = data;
	do {
		if (!current())
			return false;
		unsigned n = MIN(size, CDC_DATA_SIZE);
		/* A full FIFO can transmit immediately. Finish any read-modify-write
		 * of CONFIG before that can change the hardware data toggle. */
		USB_EP_CONTROL((ep + 1)) &= ~USB_EP_CONTROL_COMMIT;
		uint32_t cfg = USB_EP_CONFIG((ep + 1)) & ~(USB_EP_CONFIG_ZLP | USB_EP_CONFIG_NAK);
		USB_EP_CONFIG((ep + 1)) = n ? cfg : cfg | USB_EP_CONFIG_ZLP;
		USB_EP_DONE_INT_STATUS_LOW = BIT(ep);
		USB_EP_READY_INT_STATUS_LOW = BIT(ep);
		for (unsigned i = 0; i < n; ++i)
			USB_EP_DATA((ep + 1)) = *p++;
		/* COMMIT terminates a short packet. At 64 bytes it would queue
		 * an extra ZLP, ending a multi-packet read after its first packet. */
		if (n < CDC_DATA_SIZE)
			USB_EP_CONTROL((ep + 1)) |= USB_EP_CONTROL_COMMIT;
		uint32_t start = hal_stm_us();
		while (!sent(ep, n < CDC_DATA_SIZE)) {
			if (!current() || hal_stm_us() - start > 2000000)
				return false;
		}
		size -= n;
	} while (size);
	return true;
}

bool usb_send(const void *data, unsigned size) {
	return bulk_send(CDC_DATA_IN_EP, data, size);
}

bool usb_adb_send(const void *data, unsigned size) {
	return bulk_send(composite ? ADB_IN : CDC_DATA_IN_EP, data, size);
}
