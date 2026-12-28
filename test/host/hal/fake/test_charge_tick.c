/* SPDX-License-Identifier: MIT */
/*
 * The charging tick's samples against layer 1's transmit bursts (hal/charge_tick.h, hal/tpu.h): the
 * mark comes from the window that runs, not the one just published, and a marked sample makes one
 * tick 2 ms short.
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/adc.h>
#include <hal/adc_burst.h>
#include <hal/charge_tick.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/rf.h>
#include <hal/stm.h>
#include <hal/tpu.h>
#include <pmb887x.h>

#include "../../lib/check.h"

#define REGS 2048
static struct {
	uint32_t addr, value;
} reg[REGS];
static unsigned regs;

volatile uint32_t *fake_mmio32(uint32_t addr) {
	unsigned i = 0;
	while (i < regs && reg[i].addr != addr)
		i++;
	if (i == regs) {
		CHECK(regs < REGS);
		reg[regs++].addr = addr;
	}
	return &reg[i].value;
}

static uint32_t us;
uint32_t hal_stm_us(void) {
	GPTU_T2(GPTU1) += 26;
	return ++us;
}

static hal_irq_handler_t tick_isr, frame_isr, burst_isr;
int hal_irq_attach(int irq, hal_irq_handler_t h, void *a) {
	(void)a;
	if (irq == VIC_GPTU1_SRC6_IRQ)
		tick_isr = h;
	if (irq == VIC_TPU_INT0_IRQ)
		frame_isr = h;
	if (irq == VIC_TPU_INT_GP0_IRQ)
		burst_isr = h;
	return 0;
}
int hal_irq_set_prio(int irq, int p) {
	(void)irq;
	(void)p;
	return 0;
}
void hal_irq_enable(int irq) {
	(void)irq;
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
void hal_sem_init(hal_sem_t *s, unsigned int v) {
	(void)s;
	(void)v;
}
void hal_sem_post(hal_sem_t *s) {
	(void)s;
}
bool hal_sem_timedwait(hal_sem_t *s, uint32_t ms) {
	(void)s;
	(void)ms;
	return true;
}
void hal_log(enum hal_log_level l, const char *f, ...) {
	(void)l;
	(void)f;
}
uint32_t hal_rf_end(void) {
	return 0;
}
enum hal_rf_tx_layout hal_rf_tx_layout(void) {
	return HAL_RF_TX_EL71;
}

unsigned int hal_rf_end_bytes(void) {
	return 1;
}
static bool uc;
void hal_pmic_charge_uc_low(void) {
	uc = false;
}
void hal_pmic_charge_uc_high(void) {
	uc = true;
}
bool hal_pmic_charge_uc_is_high(void) {
	return false;
}
void hal_pmic_charge_uc_crash_low(void) {}
const struct fw89_board *fw89_board(void) {
	static const struct fw89_board b = {.adc_battery = 1};
	return &b;
}
/* A conversion takes 200 ticks of the TPU. */
static uint16_t code = 0x900;
static unsigned conversions;
int hal_adc_measure_irq(unsigned int ch, uint16_t *n, uint16_t *i) {
	CHECK_INT(ch, 1);
	*n = code;
	*i = 0x1000 - code;
	conversions++;
	TPU_COUNTER += 200;
	return 0;
}

static void frame(int irq, void *arg) {
	(void)irq;
	(void)arg;
}

/* A normal burst's window (gsm-l1.md fact 18), its closing group and one receive. */
static void publish(unsigned int bank, uint32_t groups) {
	const struct hal_tpu_event ev[] = {
	        {HAL_TPU_SET, 10, 0x01BE, HAL_TPU_DEC(HAL_TPU_RXON)},
	        {HAL_TPU_SET, 1, 0x0F34, HAL_TPU_DEC(HAL_TPU_TXON)},
	        {HAL_TPU_CLEAR, 1, 0x15A6, HAL_TPU_DEC(HAL_TPU_TXOFF)},
	        {HAL_TPU_SET, 31, 0x7FF8, HAL_TPU_TOUT(0)},
	};
	hal_tpu_publish(bank, ev, 4, groups | HAL_TPU_GROUP(31));
}

/* One tick with the TPU at counter: the sample's mark, and the reload value it leaves. */
static bool sample(uint32_t counter, uint32_t *rc) {
	struct hal_charge_sample s;
	TPU_COUNTER = counter;
	tick_isr(0, NULL);
	CHECK_INT(hal_charge_tick_samples(&s, 1, NULL), 1);
	*rc = GPTU_T2RC0(GPTU1);
	return s.burst;
}

static void strobes(unsigned n, uint32_t counter) {
	while (n--) {
		TPU_COUNTER = counter;
		burst_isr(0, NULL);
	}
}

/* hal/adc_burst.h: every 12th burst converts, the lowest is kept until it is taken. */
static void bursts(void) {
	uint16_t n = 1, i = 2;
	CHECK_INT(hal_adc_burst_start(1), 0);
	CHECK(TPU_GP_SRC(0) & MOD_SRC_SRE);
	CHECK_INT(hal_adc_burst_take(&n, &i), 0);
	CHECK(n == 1 && i == 2);
	hal_tpu_init(HAL_TPU_FRAME_TICKS);
	CHECK(TPU_GP_SRC(0) & MOD_SRC_SRE);
	conversions = 0;
	strobes(1, 0x13F2); /* no transmit window runs */
	CHECK_INT(conversions, 0);
	publish(1, HAL_TPU_GROUP(1));
	frame_isr(0, NULL);
	code = 0x980;
	strobes(HAL_ADC_BURST_EVERY, 0x13F2);
	code = 0x940;
	strobes(HAL_ADC_BURST_EVERY, 0x13F2);
	code = 0x9A0;
	strobes(HAL_ADC_BURST_EVERY, 0x13F2);
	CHECK_INT(conversions, 3);
	/* Served after the burst and its recovery: nothing, and the next strobe converts. */
	strobes(1, 0x15A6 + 2000);
	CHECK_INT(conversions, 3);
	strobes(1, 0x13F2);
	CHECK_INT(conversions, 4);
	CHECK_INT(hal_adc_burst_take(&n, &i), 4);
	CHECK_INT(n, 0x940);
	CHECK_INT(i, 0x1000 - 0x940);
	CHECK_INT(hal_adc_burst_take(&n, &i), 0);
}

static uint32_t rest_ticks(unsigned n) {
	struct hal_charge_sample s = {0};
	while (n--) {
		tick_isr(0, NULL);
		while (hal_charge_tick_samples(&s, 1, NULL))
			;
	}
	return s.since_off;
}

/* The time at rest counts from the end of any current, not only of a pulse. */
static void rest(void) {
	hal_charge_tick_stop();
	CHECK_INT(hal_charge_tick_start(), 0);
	const uint32_t all = 1;
	hal_charge_tick_sampling(&all, 1, true);
	CHECK_INT(rest_ticks(3), UINT32_MAX);
	hal_charge_pulse_stop(true);
	CHECK_INT(rest_ticks(5), 0);
	hal_charge_pulse_stop(false);
	CHECK_INT(rest_ticks(1), 1);
	hal_charge_pulse_stop(false);
	CHECK_INT(rest_ticks(6), 7);
	/* After pulses, stopped in one. */
	hal_charge_pulse(4, 9);
	CHECK_INT(rest_ticks(4), 0);
	CHECK_INT(rest_ticks(3), 3);
	rest_ticks(7);
	hal_charge_pulse(0, 0);
	CHECK_INT(rest_ticks(2), 2);
	/* A steady current after them, then a new plug-in. */
	hal_charge_pulse_stop(true);
	CHECK_INT(rest_ticks(20), 0);
	hal_charge_pulse_stop(false);
	CHECK_INT(rest_ticks(2), 2);
	hal_charge_tick_stop();
	CHECK_INT(hal_charge_tick_start(), 0);
	hal_charge_tick_sampling(&all, 1, true);
	CHECK_INT(rest_ticks(2), UINT32_MAX);
}

/* The next phase's length in ticks; it must be at the level given. */
static unsigned phase(bool high) {
	unsigned n = 0;
	CHECK_INT(uc, high);
	do {
		tick_isr(0, NULL);
		n++;
	} while (uc == high && n < 100);
	return n;
}

/* The SGOLD stocks' pulses, the numbers from their own code (tools/re/charge_compare.py): SL65v53 at
   duty 90, 22 ticks high and 3 low, one low phase of 12 in 644 ticks; each check starts with the
   low phase at its first tick. */
static void sgold_pulses(void) {
	hal_charge_pulse_form(true, 12, 644);
	hal_charge_pulse_stop(false);
	hal_charge_pulse(22, 3);
	CHECK_INT(uc, 0); /* the line isn't raised before the low phase */
	CHECK_INT(phase(false), 4);
	unsigned ticks = 4, rests = 0;
	while (ticks < 644 * 3) {
		CHECK_INT(phase(true), 22);
		unsigned low = phase(false);
		CHECK(low == 3 || low == 12);
		rests += low == 12;
		ticks += 22 + low;
	}
	CHECK_INT(rests, 3);
	/* A check in the middle of a pulse cuts it short. */
	tick_isr(0, NULL);
	CHECK_INT(uc, 1);
	hal_charge_pulse(22, 3);
	CHECK_INT(uc, 1);
	tick_isr(0, NULL);
	CHECK_INT(uc, 0);
	CHECK_INT(phase(false), 3);
	/* Duty 100: high at once and for good. */
	hal_charge_pulse(22, 0);
	CHECK_INT(phase(true), 100);
	hal_charge_pulse(0, 0);
	CHECK_INT(uc, 0);
	hal_charge_pulse_form(false, 0, 0);
	/* SGOLD2's start: high at once. */
	hal_charge_pulse(21, 18);
	CHECK_INT(phase(true), 21);
	CHECK_INT(phase(false), 18);
	hal_charge_pulse(0, 0);
}

int main(void) {
	uint32_t rc;
	const uint32_t all = 1;

	CHECK_INT(hal_charge_tick_start(), 0);
	const uint32_t normal = GPTU_T2RC0(GPTU1), hz = hal_charge_tick_hz();
	CHECK_INT(0u - normal, (uint32_t)((uint64_t)hz * 60000u / 13000000u));
	hal_charge_tick_sampling(&all, 1, true);

	/* The TPU never started, then with nothing but receives. */
	CHECK(!sample(0x1000, &rc));
	hal_tpu_init(HAL_TPU_FRAME_TICKS);
	CHECK_INT(hal_tpu_irq_attach(frame, NULL, 8), 0);
	publish(0, HAL_TPU_GROUP(10));
	frame_isr(0, NULL);
	CHECK(!sample(0x1000, &rc));
	CHECK_INT(rc, normal);

	/* A transmit window published in this frame runs in the next one. */
	publish(1, HAL_TPU_GROUP(1));
	CHECK(!sample(0x1000, &rc));
	frame_isr(0, NULL);
	CHECK(!sample(0x0F34 - 201, &rc));
	CHECK(!sample(0x15A6 + 1084, &rc));
	CHECK_INT(rc, normal);

	/* In the burst: marked, and the next reload is 2 ms further on, for one tick. */
	CHECK(sample(0x1200, &rc));
	CHECK_INT(rc - normal, (uint32_t)((uint64_t)hz * 2000u / 1000000u));
	CHECK(sample(0x1200, &rc)); /* this tick is still long; no second slip on top */
	CHECK_INT(rc, normal);
	CHECK(!sample(0x1200 - 4333, &rc));
	CHECK_INT(rc, normal);

	/* Both edges: a conversion that ends in the burst, one that starts in the recovery. */
	CHECK(sample(0x0F34 - 100, &rc));
	CHECK(sample(0x15A6 + 1000, &rc));
	/* No new window: the last one runs again, and so does its mark. */
	frame_isr(0, NULL);
	CHECK(sample(0x1200, &rc));
	/* The transmit group off again. */
	publish(0, HAL_TPU_GROUP(10));
	frame_isr(0, NULL);
	CHECK(!sample(0x1200, &rc));
	/* The radio stops in a transmit window. */
	publish(1, HAL_TPU_GROUP(1));
	frame_isr(0, NULL);
	hal_tpu_stop();
	CHECK(!sample(0x1200, &rc));
	bursts();
	rest();
	hal_charge_tick_sampling(&all, 1, false);
	sgold_pulses();
	return check_result("test_charge_tick");
}
