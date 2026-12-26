/* SPDX-License-Identifier: MIT */
/*
 * hal/usb on fake/pmb887x.h's register file: what is connected before the pull-up (doc/hw/usb.md,
 * "Connector order"), the second try on a silent bus, and the PC's sleep ("Suspend and resume").
 */
#include <stdio.h>
#include <string.h>

#include <board.h>

/* The bsp's control endpoint is part of this file. */
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "../../../hal/src/usb/usb.c"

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

static uint32_t stm, pins[HAL_GPIO_PINS], cfg_accesses, cfg_masked;
static bool irqs_off, pull_up;
static unsigned attached, slept_ms, off_ms;

volatile uint32_t *fake_mmio32(uint32_t addr) {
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
	pins[pin] = config;
}

/* From here the PC sees the phone: everything else must be ready. */
int hal_pmic_usb(bool attach) {
	if (attach && !pull_up) {
		attached++;
		CHECK(pins[FW89_GPIO_SERIAL_EN] == (HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT));
		CHECK(USB_CFG == (USB_CFG_PHY_ENABLE | USB_CFG_DRIVE_ENABLE));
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

static bool set_configuration(unsigned n) {
	const uint8_t setup[8] = {0, USB_REQ_SET_CONFIGURATION, (uint8_t)n};
	for (unsigned i = 0; i < 8; i++)
		USB_SETUP_PACKET(i) = setup[i];
	USB_EP_CONFIG(EP0_OUT_SLOT) = USB_EP_CONFIG_SETUP;
	USB_GLOBAL_INT_STATUS = USB_GLOBAL_INT_STATUS_EP0_OUT;
	bool ready = usb_configured();
	USB_GLOBAL_INT_STATUS = 0;
	return ready;
}

int main(void) {
	const uint32_t suspend = USB_EVENT_INT_STATUS_SUSPEND, resume = USB_EVENT_INT_STATUS_RESUME;
	const uint32_t reset = USB_EVENT_INT_STATUS_RESET, idle = USB_PHY_CONTROL_SUSPEND;

	fw89_board_set(&fw89_boards[0]);
	const bool s75 = fw89_board_is(FW89_PHONE_S75);
	CHECK(usb_start(2, "0123456789AB"));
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
	CHECK(set_configuration(1));
	uint32_t generation = usb.generation;

	/* The PC sleeps and wakes: the same session, and commands go on. */
	for (int i = 0; i < 2; i++) {
		cfg_accesses = cfg_masked = 0;
		CHECK(bus(suspend, idle) && suspended);
		CHECK(cfg_accesses >= 4 && cfg_masked == cfg_accesses);
		CHECK(USB_CFG == (USB_CFG_PHY_ENABLE | USB_CFG_DRIVE_ENABLE) && pull_up);
		CHECK((USB_EVENT_INT_ENABLE & resume) && !(USB_EVENT_INT_ENABLE & suspend));
		cfg_accesses = 0;
		CHECK(bus(suspend, idle) && !cfg_accesses);
		CHECK(bus(resume, 0) && !suspended);
		CHECK(USB_EVENT_INT_ENABLE & suspend);
	}
	/* Awake again before the worker looked. */
	CHECK(bus(suspend, 0) && !suspended);
	CHECK(usb.generation == generation && !usb_deconfigured());

	/* A PC that resets the port when it wakes gets its disks back. */
	CHECK(bus(suspend, idle));
	CHECK(!bus(reset, 0) && !suspended && !usb_deconfigured());
	CHECK(set_configuration(1) && usb.generation != generation);

	/* "Safely remove" still ends the session. */
	CHECK(!set_configuration(0) && usb_deconfigured());
	usb_stop();
	CHECK(!pull_up);
	if (!failures)
		printf("test_usb_bus: all checks passed\n");
	return failures ? 1 : 0;
}
