/* SPDX-License-Identifier: MIT */
/* PMB8876 device mode. See doc/hw/usb.md and the MIT pmb887x-dev lib/usb.c. */
#include <board.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/stm.h>
#include <platform/usb.h>
#include <pmb887x.h>

/* Supply the BSP control endpoint with FW89's timer and register shim. */
#define USB_CDC_CONSOLE_ENDPOINTS
#define MIN(a, b)     ((a) < (b) ? (a) : (b))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
typedef uint32_t stopwatch_t;
#define stopwatch_get           hal_stm_us
#define stopwatch_elapsed_ms(t) ((hal_stm_us() - (t)) / 1000)
#include <lib/usb-cdc-acm.c>

#define IN_SLOT  (CDC_DATA_IN_EP + 1)
#define OUT_SLOT (CDC_DATA_OUT_EP + 1)

static uint32_t saved_pin, saved_clock, saved_div;
static uint32_t session;
static bool halted;
static hal_sem_t control;
static uint32_t started;
static bool reported, saw_reset, saw_setup;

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

bool usb_device_init(void) {
	SCU_RST_REQ |= SCU_RST_REQ_USB;
	SCU_RST_REQ &= ~SCU_RST_REQ_USB;
	USB_CLC = 1 << MOD_CLC_RMC_SHIFT;
	USB_CONTROL = 0;
	USB_CFG = USB_CFG_DRIVE_ENABLE;
	/* USB_MODE pulls D+ up independently of the controller on the S75. */
	hal_gpio_config(FW89_GPIO_SERIAL_EN, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT);
	if (hal_pmic_usb(false) < 0) {
		hal_log(HAL_LOG_ERR, "usb: regulator setup failed");
		return false;
	}
	hal_msleep(90);
	USB_CONTROL = USB_CONTROL_ENABLE;
	return true;
}

bool usb_device_attach(void) {
	USB_CFG = USB_CFG_PHY_ENABLE | USB_CFG_DRIVE_ENABLE;
	if (hal_pmic_usb(true) < 0) {
		hal_log(HAL_LOG_ERR, "usb: D+ pull-up failed");
		return false;
	}
	return true;
}

void usb_stop(void) {
	hal_irq_disable(VIC_USB_IRQ);
	hal_sem_destroy(&control);
	USB_GLOBAL_INT_ENABLE = 0;
	if (hal_pmic_usb(false) < 0)
		hal_log(HAL_LOG_ERR, "usb: D+ disconnect failed");
	USB_CFG = 0;
	USB_CONTROL = 0;
	hal_gpio_config(FW89_GPIO_SERIAL_EN, saved_pin);
	hal_irqstate_t s = hal_irq_save();
	CGU_CON2 = (CGU_CON2 & ~CGU_CON2_CLK48M_CLKSEL) | saved_clock;
	CGU_CON3 = (CGU_CON3 & ~CGU_CON3_CLK48M_CLKDIV) | saved_div;
	if (saved_clock != CGU_CON2_CLK48M_CLKSEL_PHASE4 && !(CGU_CON3 & CGU_CON3_CLKOUT2_EN) &&
	        (CGU_CON3 & CGU_CON3_MMCI_CLKSEL) == CGU_CON3_MMCI_CLKSEL_DISABLE)
		CGU_OSC &= ~(CGU_OSC_PHASE4_POWER_UP | CGU_OSC_PHASE4_BYPASS_N);
	hal_irq_restore(s);
}

bool usb_start(unsigned units) {
	static const struct usb_identity identity = {.manufacturer = "FW89", .product = "FW89 Storage"};
	hal_irq_disable(VIC_USB_IRQ);
	if (hal_irq_attach(VIC_USB_IRQ, control_irq, NULL) < 0)
		return false;
	hal_irq_set_prio(VIC_USB_IRQ, HAL_IRQ_PRIO_DEFAULT);
	hal_sem_init(&control, 0);
	saved_pin = hal_gpio_get_config(FW89_GPIO_SERIAL_EN);
	hal_irqstate_t s = hal_irq_save();
	saved_clock = CGU_CON2 & CGU_CON2_CLK48M_CLKSEL;
	saved_div = CGU_CON3 & CGU_CON3_CLK48M_CLKDIV;
	CGU_OSC |= CGU_OSC_PHASE4_POWER_UP | CGU_OSC_PHASE4_BYPASS_N;
	hal_irq_restore(s);
	hal_msleep(1);
	s = hal_irq_save();
	CGU_CON3 = (CGU_CON3 & ~CGU_CON3_CLK48M_CLKDIV) | CGU_CON3_CLK48M_CLKDIV_DIV2;
	CGU_CON2 = (CGU_CON2 & ~CGU_CON2_CLK48M_CLKSEL) | CGU_CON2_CLK48M_CLKSEL_PHASE4;
	hal_irq_restore(s);
	usb_set_identity(&identity);
	if (usb_msc_start(units - 1)) {
		started = hal_stm_us();
		reported = saw_reset = saw_setup = false;
		return true;
	}
	usb_stop();
	return false;
}

bool usb_configured(void) {
	uint32_t events = USB_EVENT_INT_STATUS;
	saw_reset |= (events & USB_EVENT_INT_STATUS_RESET) != 0;
	saw_setup |= (USB_GLOBAL_INT_STATUS & USB_GLOBAL_INT_STATUS_EP0_OUT) != 0;
	struct usb_cdc_status state = usb_cdc_poll();
	if (!reported && !state.configured && hal_stm_us() - started >= 3000000) {
		reported = true;
		hal_log(HAL_LOG_WARN, "usb: waiting reset=%d setup=%d addr=%u serial=%d", saw_reset,
		        saw_setup, (unsigned)(USB_DEVICE_ADDRESS & USB_DEVICE_ADDRESS_ADDRESS),
		        hal_gpio_read(FW89_GPIO_SERIAL_EN));
	}
	if (state.configured)
		reported = true;
	if (session != state.generation) {
		session = state.generation;
		halted = false;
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
	return USB_EP_COUNT(CDC_DATA_OUT_EP - 1) & GENMASK(10, 0);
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
	if (!(USB_EP_READY_INT_STATUS_LOW & BIT(CDC_DATA_IN_EP)))
		return false;
	uint32_t count = USB_EP_COUNT(CDC_DATA_IN_EP - 1);
	return (count & GENMASK(10, 0)) == CDC_FIFO_SIZE && (count & (USB_EP_COUNT_HIGH_EMPTY << 8));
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
