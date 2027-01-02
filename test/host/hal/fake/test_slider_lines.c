/* SPDX-License-Identifier: MIT */
/*
 * The slider's lines on the SGOLD phones: platform/input and hal/gpio on a register file. The SL65
 * gets the registers its stock writes (doc/hw/sl65-slider.md facts 2-4, 7, 8), and the ringer's
 * channel of the same CAPCOM stays. The SK65 gets its keypad controller's and switches' lines
 * (doc/hw/sgold-sk65.md fact 8) and reads the controller only when that asks. The other phones have none.
 */
#include <sys/wait.h>
#include <unistd.h>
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
static bool sk65;
static uint8_t events[4]; /* what the SK65's controller has queued */
static unsigned int reads;
static bool read_fails;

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
} irqs[8];
static unsigned int nirqs;

int hal_irq_attach(int irq, hal_irq_handler_t fn, void *arg) {
	CHECK(nirqs < 8);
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

/* The SK65's own keyboard, which the SL65 hasn't. */
bool hal_sk65_init(void) {
	CHECK(sk65);
	GPIO_PIN(3) = GPIO_PIN(5) = 3;
	GPIO_PIN(7) = 3 | GPIO_DATA;
	GPIO_PIN(3) |= GPIO_DATA; /* open */
	return true;
}
bool hal_sk65_ru(void) {
	return false;
}
bool hal_sk65_read(uint8_t out[16]) {
	memset(out, 0, 16);
	if (GPIO_PIN(7) & GPIO_DATA)
		return true;
	reads++;
	if (read_fails)
		return false;
	memcpy(out, events, sizeof(events));
	GPIO_PIN(7) |= GPIO_DATA;
	return true;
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

static void raise_irq(int irq) {
	for (unsigned int i = 0; i < nirqs; i++)
		if (irqs[i].irq == irq)
			irqs[i].fn(irq, irqs[i].arg);
}

static void expander(uint8_t first, uint8_t second, bool edge) {
	events[0] = first;
	events[1] = second;
	GPIO_PIN(7) = 3;
	if (edge)
		raise_irq(VIC_SCU_EXTI1_IRQ);
}

static void sk65_lines(void) {
	const uint32_t enabled = MOD_SRC_SRE | MOD_SRC_CLRR;
	struct input_event ev;

	sk65 = true;
	nirqs = 0;
	CAPCOM_CLC(CAPCOM0_BASE) = CAPCOM_CLC(CAPCOM1_BASE) = MOD_CLC_DISS;
	CAPCOM_CCM0(CAPCOM1_BASE) = 0x0200;
	SCU_EXTI_EDGE = 0x0410;
	CHECK_INT(input_init(NULL), 0);
	CHECK_INT(SCU_EXTI_EDGE, 0x0418);
	CHECK_INT(CAPCOM_CCM0(CAPCOM0_BASE), 3);
	CHECK_INT(CAPCOM_CCM0(CAPCOM1_BASE), 0x0203);
	CHECK_INT(CAPCOM_CC0_SRC(CAPCOM0_BASE), MOD_SRC_SRE);
	CHECK_INT(CAPCOM_CC0_SRC(CAPCOM1_BASE), MOD_SRC_SRE);

	/* Queued before the start read: found by the level, without spinning until then. */
	expander(0xA9, 0, true);
	CHECK(!input_wait(&ev, 200));
	CHECK_INT(SCU_EXTI1_SRC, enabled);
	CHECK_INT(reads, 1);
	expander(0x29, 0, true);
	CHECK(!input_wait(&ev, 0));

	/* Idle: not one read, and nothing to wait for. */
	reads = 0;
	uint64_t before = now;
	CHECK(!input_wait(&ev, 60000));
	CHECK(reads == 0 && now == before + 60000000u);

	/* A phone whose line gives no edge: its level is looked at. In a child, which alone learns it. */
	pid_t child = fork();
	if (!child) {
		for (unsigned int i = 0; i < 4; i++) {
			expander(0x83, 0, false);
			CHECK(input_wait(&ev, 40) && ev.type == INPUT_PRESS);
			expander(0x03, 0, false);
			CHECK(input_wait(&ev, 40) && ev.type == INPUT_RELEASE);
		}
		_exit(failures != 0);
	}
	int status = -1;
	CHECK(waitpid(child, &status, 0) == child && status == 0);

	expander(0x83, 0, true);
	CHECK(input_wait(&ev, 0) && ev.type == INPUT_PRESS);
	/* The release falls between the read and the next wait, its edge lost: 10 ms later. */
	expander(0x03, 0, false);
	before = now;
	CHECK(input_wait(&ev, 100) && ev.type == INPUT_RELEASE);
	CHECK(now - before <= 11000);

	reads = 0;
	read_fails = true;
	expander(0x83, 0, true);
	CHECK(!input_wait(&ev, 50));
	CHECK_INT(reads, 1);
	read_fails = false;
	CHECK(input_wait(&ev, 100) && ev.type == INPUT_PRESS);

	/* A switch: after the debounce. */
	before = now;
	GPIO_PIN(3) = 3;
	raise_irq(VIC_CAPCOM0_CC0_IRQ);
	CHECK_INT(CAPCOM_CC0_SRC(CAPCOM0_BASE), MOD_SRC_CLRR);
	do
		CHECK(input_wait(&ev, 1000));
	while (ev.type != INPUT_SLIDER);
	CHECK(now - before >= 97000);
	CHECK_INT(CAPCOM_CC0_SRC(CAPCOM0_BASE), MOD_SRC_SRE);
}

int main(int argc, char *argv[]) {
	const struct fw89_board *with = NULL;

	for (unsigned int i = 0; i < FW89_IMAGE_BOARDS; i++) {
		const struct fw89_board *b = &fw89_boards[i];
		if (b->phone == (argc > 1 && !strcmp(argv[1], "sk65") ? FW89_PHONE_SK65 : FW89_PHONE_SL65))
			with = b;
		else
			CHECK(!b->slider_gpios || b->phone == FW89_PHONE_SK65 || b->phone == FW89_PHONE_SL65);
	}
	CHECK(with != NULL);
	if (with) {
		fw89_board_set(with);
		if (with->phone == FW89_PHONE_SK65)
			sk65_lines();
		else
			sl65();
	}
	return check_result("test_slider_lines");
}
