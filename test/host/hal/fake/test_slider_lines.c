/* SPDX-License-Identifier: MIT */
/*
 * The slider's lines on the SGOLD phones: platform/input and hal/gpio on a register file. The SL65
 * gets the registers its stock writes (doc/hw/sl65-slider.md facts 2-4, 7, 8), and the ringer's
 * channel of the same CAPCOM stays; every other phone's registers aren't touched.
 */
#include <stdarg.h>
#include <string.h>

#include <board.h>
#define FW89_REGS_PMB8875
#include <pmb887x.h>

#include <hal/gpio.h>
#include <hal/keypad.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/input.h>

#include "../../lib/check.h"

#define RINGER 0x0070u /* CAPCOM1 CC5 in compare mode 7 */
#define EDGES  0x0390u /* the other lines' edges */

static struct {
	uint32_t addr;
	uint32_t value;
} regs[64];
static unsigned int nregs;
static uint64_t now = 1000000;

volatile uint32_t *fake_mmio32(uint32_t addr) {
	for (unsigned int i = 0; i < nregs; i++)
		if (regs[i].addr == addr)
			return &regs[i].value;
	CHECK(nregs < 64);
	regs[nregs].addr = addr;
	return &regs[nregs++].value;
}

static struct {
	int irq, prio;
	bool on;
	hal_irq_handler_t fn;
	void *arg;
} irqs[4];
static unsigned int nirqs;

int hal_irq_attach(int irq, hal_irq_handler_t fn, void *arg) {
	CHECK(nirqs < 4);
	irqs[nirqs].irq = irq;
	irqs[nirqs].fn = fn;
	irqs[nirqs++].arg = arg;
	return 0;
}
int hal_irq_set_prio(int irq, int prio) {
	for (unsigned int i = 0; i < nirqs; i++)
		if (irqs[i].irq == irq)
			irqs[i].prio = prio;
	return 0;
}
void hal_irq_enable(int irq) {
	for (unsigned int i = 0; i < nirqs; i++)
		if (irqs[i].irq == irq)
			irqs[i].on = true;
}
void hal_irq_disable(int irq) {
	(void)irq;
}
hal_irqstate_t hal_irq_save(void) {
	return 0;
}
void hal_irq_restore(hal_irqstate_t s) {
	(void)s;
}
uint64_t hal_time_us(void) {
	return now;
}
void hal_sem_init(hal_sem_t *s, unsigned int v) {
	(void)s;
	(void)v;
}
void hal_sem_post(hal_sem_t *s) {
	(void)s;
}
void hal_sem_wait(hal_sem_t *s) {
	(void)s;
	now += 1000;
}
bool hal_sem_timedwait(hal_sem_t *s, uint32_t ms) {
	(void)s;
	now += (ms ? ms : 1) * 1000u;
	return false;
}
void hal_log(enum hal_log_level l, const char *fmt, ...) {
	(void)l;
	(void)fmt;
}
int hal_keypad_init(hal_keypad_handler_t fn, void *arg) {
	(void)fn;
	(void)arg;
	return 0;
}
void hal_keypad_read(struct hal_keypad_scan *scan) {
	memset(scan, 0, sizeof(*scan));
}
hal_keypad_keys_t hal_keypad_decode(const struct hal_keypad_scan *scan) {
	(void)scan;
	return 0;
}
bool hal_keypad_end_held(void) {
	return false;
}

/* The SK65's own keyboard, which this phone hasn't. */
bool hal_sk65_init(void) {
	CHECK(false);
	return false;
}
bool hal_sk65_ru(void) {
	return false;
}
bool hal_sk65_read(uint8_t events[16]) {
	(void)events;
	return false;
}

/* The switches' levels, then the interrupt of the one whose edge it was. */
static void move(bool sensor0, bool sensor1, int irq) {
	GPIO_PIN(18) = 0x4 | (sensor0 ? GPIO_DATA : 0);
	GPIO_PIN(6) = 0x3 | (sensor1 ? GPIO_DATA : 0);
	for (unsigned int i = 0; i < nirqs; i++)
		if (irqs[i].irq == irq)
			irqs[i].fn(irq, irqs[i].arg);
}

static int position(void) {
	struct input_event ev;
	if (!input_wait(&ev, 0) || ev.type != INPUT_SLIDER)
		return -1;
	return input_slider_position(ev.value);
}

static void sl65(void) {
	const uint32_t enabled = MOD_SRC_SRE | MOD_SRC_CLRR;
	struct input_event ev;

	CHECK(fw89_board()->slider);
	CAPCOM_CLC(CAPCOM1_BASE) = MOD_CLC_DISS;
	CAPCOM_CCM1(CAPCOM1_BASE) = RINGER;
	SCU_EXTI_EDGE = EDGES;
	CHECK_INT(input_init(NULL), 0);

	CHECK_INT(GPIO_PIN(18), 0x0004);
	CHECK_INT(GPIO_PIN(6), 0x0003);
	CHECK_INT(SCU_EXTI_EDGE, EDGES | 3);
	CHECK_INT(SCU_EXTI0_SRC, enabled);
	CHECK_INT(CAPCOM_CLC(CAPCOM1_BASE), 0x0100);
	CHECK_INT(CAPCOM_CCM1(CAPCOM1_BASE), RINGER | 3);
	CHECK_INT(CAPCOM_CC4_SRC(CAPCOM1_BASE), enabled);
	CHECK_INT(nirqs, 2);
	CHECK_INT(irqs[0].irq, VIC_SCU_EXTI0_IRQ);
	CHECK_INT(irqs[1].irq, VIC_CAPCOM1_CC4_IRQ);
	CHECK(irqs[0].prio == 2 && irqs[1].prio == 2 && irqs[0].on && irqs[1].on);

	CHECK(!input_wait(&ev, 200)); /* past the start's own time */
	/* Closing: half-way as the second switch leaves its end, then the first one's end. Each counts
	   at once. */
	uint64_t before = now;
	move(true, true, VIC_CAPCOM1_CC4_IRQ);
	CHECK_INT(position(), INPUT_SLIDER_BETWEEN);
	move(false, true, VIC_SCU_EXTI0_IRQ);
	CHECK_INT(position(), INPUT_SLIDER_CLOSED);
	move(true, true, VIC_SCU_EXTI0_IRQ);
	CHECK_INT(position(), INPUT_SLIDER_BETWEEN);
	move(true, false, VIC_CAPCOM1_CC4_IRQ);
	CHECK_INT(position(), INPUT_SLIDER_OPEN);
	CHECK(now == before);
	CHECK_INT(SCU_EXTI0_SRC, enabled);
	CHECK_INT(CAPCOM_CC4_SRC(CAPCOM1_BASE), enabled);
	CHECK_INT(CAPCOM_CCM1(CAPCOM1_BASE), RINGER | 3);
}

int main(void) {
	const struct fw89_board *with = NULL;

	for (unsigned int i = 0; i < FW89_IMAGE_BOARDS; i++) {
		const struct fw89_board *b = &fw89_boards[i];
		if (b->phone == FW89_PHONE_SL65)
			with = b;
		else
			CHECK(!b->slider && (!b->slider_gpios || b->phone == FW89_PHONE_SK65));
	}
	CHECK(with != NULL);
	if (with) {
		fw89_board_set(with);
		sl65();
	}
	return check_result("test_slider_lines");
}
