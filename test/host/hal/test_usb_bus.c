/* SPDX-License-Identifier: MIT */
/*
 * hal/usb on fake/pmb887x.h's register file: what is connected before the pull-up (doc/hw/usb.md,
 * "Connector order"), the second try on a silent bus, and the PC's sleep ("Suspend and resume"). On an
 * SGOLD phone also the stocks' whole order from the pins to the pull-up ("SGOLD phones").
 */
#include <stdio.h>
#include <string.h>

#include <board.h>

/* The bsp's control endpoint is part of this file. */
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "../../../hal/src/usb/usb.c"

#define PULL_UP 0xffffffffu /* a write like the others in the log */

static int failures;

#define CHECK(c) \
	do { \
		if (!(c)) { \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			failures++; \
		} \
	} while (0)

static struct {
	uint32_t addr, value;
} regs[256];

#ifdef FW89_BOARD_CPU_PMB8875
#define S75 true /* the same connector */
#else
#define S75 fw89_board_is(FW89_PHONE_S75)
#endif

/* The order of the registers' changes, found at the next access: a write of the same value isn't. */
static struct {
	uint32_t reg, value;
} log_[1024];
static unsigned logged;

static void note(uint32_t reg, uint32_t value) {
	if (logged < ARRAY_SIZE(log_))
		log_[logged++].reg = reg, log_[logged - 1].value = value;
}

static void note_changes(void) {
	static uint32_t seen[ARRAY_SIZE(regs)];
	for (size_t i = 0; i < ARRAY_SIZE(regs) && regs[i].addr; i++)
		if (regs[i].value != seen[i])
			note(regs[i].addr, seen[i] = regs[i].value);
}

static uint32_t stm, pins[HAL_GPIO_PINS], cfg_accesses, cfg_masked;
static bool irqs_off, pull_up;
static unsigned attached, slept_ms, off_ms;

volatile uint32_t *fake_mmio32(uint32_t addr) {
	note_changes();
	if (addr == USB_BASE + 0x804) {
		cfg_accesses++;
		cfg_masked += irqs_off;
	}
	for (size_t i = 0; i < ARRAY_SIZE(regs); i++) {
		if (!regs[i].addr)
			regs[i].addr = addr;
		if (regs[i].addr == addr)
			return &regs[i].value;
	}
	__builtin_trap();
}

uint32_t hal_stm_us(void) {
	return stm += 10;
}

void hal_msleep(uint32_t ms) {
	stm += ms * 1000;
	slept_ms += ms;
	off_ms += pull_up ? 0 : ms;
}

uint32_t hal_gpio_get_config(unsigned int pin) {
	return pins[pin];
}

void hal_gpio_config(unsigned int pin, uint32_t config) {
	note_changes();
	if (pins[pin] != config)
		note(pin, config);
	pins[pin] = config;
}

/* From here the PC sees the phone: everything else must be ready. */
int hal_pmic_usb(bool attach) {
	note_changes();
	note(PULL_UP, attach);
	if (attach && !pull_up) {
		attached++;
		CHECK(pins[FW89_GPIO_SERIAL_EN] == (HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT));
		CHECK(USB_CFG == PHY_ON);
		CHECK(USB_CONTROL == USB_CONTROL_ENABLE && USB_EP_ENABLE_LOW == BIT(0));
		CHECK(USB_GLOBAL_INT_ENABLE);
	}
	pull_up = attach;
	return 0;
}

int hal_pmic_read(uint8_t reg, uint8_t *value) {
	(void)reg;
	*value = 0;
	return 0;
}

int hal_irq_attach(int irq, hal_irq_handler_t handler, void *arg) {
	(void)irq, (void)handler, (void)arg;
	return 0;
}

void hal_irq_enable(int irq) {
	(void)irq;
}

void hal_irq_disable(int irq) {
	(void)irq;
}

int hal_irq_set_prio(int irq, int prio) {
	(void)irq, (void)prio;
	return 0;
}

hal_irqstate_t hal_irq_save(void) {
	irqs_off = true;
	return 0;
}

void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
	irqs_off = false;
}

void hal_sem_init(hal_sem_t *sem, unsigned int value) {
	(void)sem, (void)value;
}

void hal_sem_destroy(hal_sem_t *sem) {
	(void)sem;
}

void hal_sem_post(hal_sem_t *sem) {
	(void)sem;
}

bool hal_sem_timedwait(hal_sem_t *sem, uint32_t ms) {
	(void)sem, (void)ms;
	return true;
}

void hal_log(enum hal_log_level level, const char *fmt, ...) {
	(void)level, (void)fmt;
}

/* The controller reports these events once. True: a PC uses the disks. */
static bool bus(uint32_t bits, uint32_t phy) {
	USB_PHY_CONTROL = phy;
	USB_EVENT_INT_STATUS = bits;
	USB_GLOBAL_INT_STATUS = (bits & USB_EVENT_INT_ENABLE) ? USB_GLOBAL_INT_STATUS_EVENT : 0;
	bool ready = usb_configured();
	USB_EVENT_INT_STATUS = USB_GLOBAL_INT_STATUS = 0;
	return ready;
}

static bool setup_request(uint8_t type, uint8_t request, uint8_t value) {
	const uint8_t setup[8] = {type, request, value};
	for (unsigned i = 0; i < 8; i++)
		USB_SETUP_PACKET(i) = setup[i];
	USB_EP_CONFIG(EP0_OUT_SLOT) = USB_EP_CONFIG_SETUP;
	USB_GLOBAL_INT_STATUS = USB_GLOBAL_INT_STATUS_EP0_OUT;
	bool ready = usb_configured();
	USB_GLOBAL_INT_STATUS = 0;
	return ready;
}

#ifdef FW89_BOARD_CPU_PMB8875
/* What twelve SGOLD stocks write for a cable, in their order (doc/hw/usb.md, "SGOLD phones"), without
 * the endpoints and interrupts, which are the bsp's. CGU_OSC and CGU_CON0 with this test's other bits. */
static void stock_order(void) {
	static const struct {
		uint32_t reg, value;
	} want[] = {
	        {PULL_UP, 0}, {FW89_GPIO_AC_CTS, 0x100}, {FW89_GPIO_AC_DCD, 0x100},
	        {FW89_GPIO_AC_RTS, 0x100}, {FW89_GPIO_AC_RX, 0x100}, {FW89_GPIO_AC_TX, 0x700},
	        {FW89_GPIO_SERIAL_EN, 0x700}, {FW89_GPIO_AC_RTS, HAL_GPIO_IN_ALT(2)},
	        {FW89_GPIO_AC_DCD, 0x500}, {FW89_GPIO_AC_DCD, 0x700}, {CGU_BASE + 0xA4, 0x22000012},
	        {CGU_BASE + 0xA0, 0x20111}, {CGU_BASE + 0xA0, 0x21111}, {CGU_BASE + 0xAC, 0x2000A122},
	        {USB_BASE + 0x800, 0x100}, {FW89_GPIO_SERIAL_EN, 0x500},
	        {USB_BASE + 0x804, 1}, {USB_BASE + 0x18, 1}, {PULL_UP, 1},
	};
	unsigned n = 0;
	for (unsigned i = 0; i < logged; i++) {
		uint32_t reg = log_[i].reg;
		if (reg >= USB_BASE && reg < USB_BASE + 0x1000 && reg != USB_BASE + 0x800 &&
		        reg != USB_BASE + 0x804 && reg != USB_BASE + 0x18)
			continue;
		if (reg == SCU_BASE + 0x18)
			continue;
		if (n < ARRAY_SIZE(want) && (reg != want[n].reg || log_[i].value != want[n].value))
			fprintf(stderr, "%u: %08x = %x, not %08x = %x\n", n, reg, log_[i].value, want[n].reg,
			        want[n].value), failures++;
		n++;
	}
	CHECK(n == ARRAY_SIZE(want));
}
#endif

int main(void) {
	const uint32_t suspend = USB_EVENT_INT_STATUS_SUSPEND, resume = USB_EVENT_INT_STATUS_RESUME;
	const uint32_t reset = USB_EVENT_INT_STATUS_RESET, idle = USB_PHY_CONTROL_SUSPEND;

	fw89_board_set(&fw89_boards[0]);
	const bool s75 = S75;
#ifdef FW89_BOARD_CPU_PMB8875
	CGU_OSC = 0x20101;
	CGU_CON0 = 0x10000012;
	CGU_CON2 = 0x2000E122;
	note_changes();
	logged = 0;
#endif
	CHECK(usb_start(2, true, "0123456789AB"));
#ifdef FW89_BOARD_CPU_PMB8875
	stock_order();
#endif
	CHECK(attached == 1 && slept_ms < 20);
	CHECK(usb.device.iSerialNumber && !strcmp(usb.strings[usb.device.iSerialNumber], "0123456789AB"));

	/* A silent bus: phones other than the S75 let go once and attach again. */
	for (off_ms = 0; attached == 1 && stm < 20000000; hal_msleep(100))
		bus(0, 0);
	CHECK(attached == (s75 ? 1 : 2));
	CHECK(s75 || off_ms == 90);

	/* An idle line before the PC's first reset is no sleep. */
	cfg_accesses = 0;
	CHECK(!bus(suspend, idle) && !cfg_accesses);

	CHECK(!bus(reset, 0));
	CHECK(setup_request(0, USB_REQ_SET_CONFIGURATION, 1));
	CHECK(usb.device.bMaxPacketSize0 == 64);
	CHECK(usb_config.configuration.bNumInterfaces == 2);
	CHECK(usb_config.configuration.wTotalLength == 55);
	CHECK(usb_config.adb.bInterfaceNumber == 1 && usb_config.adb.bInterfaceSubClass == 0x42);
	CHECK(USB_EP_ENABLE_LOW == 0x1f);
	CHECK(USB_EP_READY_INT_ENABLE_LOW == BIT(4));
	CHECK(USB_EP_DONE_INT_ENABLE_LOW == BIT(4));
	CHECK(USB_GLOBAL_INT_ENABLE & USB_GLOBAL_INT_ENABLE_EP_READY_LOW);
	CHECK(USB_EVENT_INT_ENABLE & USB_EVENT_INT_ENABLE_EP_DONE_LOW);
	uint32_t generation = usb.generation;

	/* A disk reset also rebuilds the endpoint table. Both ADB directions must survive. */
	CHECK(setup_request(0x21, MSC_REQ_RESET, 0));
	CHECK(usb.generation != generation && USB_EP_ENABLE_LOW == 0x1f);
	generation = usb.generation;

	/* The PC sleeps and wakes: the same session, and commands go on. */
	for (int i = 0; i < 2; i++) {
		cfg_accesses = cfg_masked = 0;
		CHECK(bus(suspend, idle) && suspended);
		CHECK(cfg_accesses >= 4 && cfg_masked == cfg_accesses);
		CHECK(USB_CFG == PHY_ON && pull_up);
		CHECK((USB_EVENT_INT_ENABLE & resume) && !(USB_EVENT_INT_ENABLE & suspend));
		cfg_accesses = 0;
		CHECK(bus(suspend, idle) && !cfg_accesses);
		CHECK(bus(resume, 0) && !suspended);
		CHECK(USB_EVENT_INT_ENABLE & suspend);
		CHECK(USB_EVENT_INT_ENABLE & USB_EVENT_INT_ENABLE_EP_DONE_LOW);
	}
	/* Awake again before the worker looked. */
	CHECK(bus(suspend, 0) && !suspended);
	CHECK(usb.generation == generation && !usb_deconfigured());

	/* A PC that resets the port when it wakes gets its disks back. */
	CHECK(bus(suspend, idle));
	CHECK(!bus(reset, 0) && !suspended && !usb_deconfigured());
	CHECK(setup_request(0, USB_REQ_SET_CONFIGURATION, 1) && usb.generation != generation);
	CHECK(USB_EVENT_INT_ENABLE & USB_EVENT_INT_ENABLE_EP_DONE_LOW);

	/* "Safely remove" still ends the session. */
	CHECK(!setup_request(0, USB_REQ_SET_CONFIGURATION, 0) && usb_deconfigured());
	usb_stop();
	CHECK(!pull_up);
	if (!failures)
		printf("test_usb_bus: all checks passed\n");
	return failures ? 1 : 0;
}
