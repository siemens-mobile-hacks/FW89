/* SPDX-License-Identifier: MIT */
/*
 * The charging tick (hal/charge_tick.h). GPTU1 is free in FW89 (GPTU0 T2A is NuttX's tick); its
 * clock is measured against the STM as the system tick's is (doc/hw/timers.md facts 9, 11), so the
 * period holds whatever the GPTU clock turns out to be on hardware: at 26 MHz it is 120,000 counts.
 * T2A counts up and reloads from T2RC0 on overflow, routed to SRC6 (fact 5's set-up on GPTU1).
 */
#include <errno.h>

#include <board.h>
#include <hal/adc.h>
#include <hal/charge_tick.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/stm.h>
#include <hal/tpu.h>
#include <pmb887x.h>

#include "charge_pulse.h"

#define TICK_SRC   6
#define TICK_IRQ   VIC_GPTU1_SRC6_IRQ
#define MEASURE_US 2000u
#define RELOAD_ON_OVERFLOW 6
#define HZ_MIN     1000000u
#define HZ_MAX     208000000u
#define QUEUE      32u /* a power of two */
#define SLIP_US    2000u /* longer than a burst and the battery's recovery */

static hal_sem_t sem;
static bool ready, running;
static uint32_t hz;
static volatile uint32_t ticks;
static uint32_t reload;

/* The reload register is read at the overflow, so a change shortens the tick after next. */
static enum { SLIP_NONE, SLIP_SET, SLIP_RUNS } slip;

static struct charge_pulse pulse;
static uint32_t off_at;
static bool off_seen;

static struct {
	bool on;
	unsigned int lap, slot;
	uint32_t mask[(HAL_CHARGE_LAP_MAX + 31) / 32];
	struct hal_charge_sample q[QUEUE];
	volatile uint32_t head, tail;
	uint32_t lost;
} smp;

static bool convert(uint32_t t) {
	if (smp.head - smp.tail >= QUEUE) {
		smp.lost++;
		return false;
	}
	struct hal_charge_sample *e = &smp.q[smp.head % QUEUE];
	e->tick = t - 1;
	e->level = pulse.on && pulse.level;
	e->since_off = pulse.level ? 0 : off_seen ? t - off_at : UINT32_MAX;
	e->burst = hal_tpu_transmitting();
	e->err = (int16_t)hal_adc_measure_irq(fw89_board()->adc_battery, &e->normal, &e->inverted);
	e->burst |= hal_tpu_transmitting();
	bool burst = e->burst;
	smp.head++;
	hal_sem_post(&sem);
	return burst;
}

static void slip_step(void) {
	if (slip == SLIP_SET) {
		GPTU_T2RC0(GPTU1) = reload;
		slip = SLIP_RUNS;
	} else if (slip == SLIP_RUNS) {
		slip = SLIP_NONE;
	}
}

static void slip_start(void) {
	if (slip != SLIP_NONE)
		return;
	GPTU_T2RC0(GPTU1) = reload + (uint32_t)((uint64_t)hz * SLIP_US / 1000000u);
	slip = SLIP_SET;
}

static void timer_stop(void) {
	GPTU_T012RUN(GPTU1) = GPTU_T012RUN_T2ACLRR | GPTU_T012RUN_T2BCLRR;
	GPTU_T012RUN(GPTU1) = 0;
}

static uint32_t measure(void) {
	timer_stop();
	GPTU_T2CON(GPTU1) = 0;
	GPTU_T2RCCON(GPTU1) = 0;
	GPTU_T2AIS(GPTU1) = 0;
	GPTU_T2BIS(GPTU1) = 0;
	GPTU_T2ES(GPTU1) = 0;
	GPTU_T2(GPTU1) = 0;
	GPTU_T012RUN(GPTU1) = GPTU_T012RUN_T2ASETR;
	uint32_t start = hal_stm_us(), now;
	while ((now = hal_stm_us()) == start)
		;
	uint32_t first = GPTU_T2(GPTU1);
	start = now;
	while ((now = hal_stm_us()) - start < MEASURE_US)
		;
	uint32_t counts = GPTU_T2(GPTU1) - first;
	timer_stop();
	return (uint32_t)((uint64_t)counts * 1000000u / (now - start));
}

static void level(bool high) {
	if (pulse.level && !high) {
		off_at = ticks;
		off_seen = true;
	}
	pulse.level = high;
	if (high)
		hal_pmic_charge_uc_high();
	else
		hal_pmic_charge_uc_low();
}

static void isr(int irq, void *arg) {
	(void)irq;
	(void)arg;
	GPTU_SRC(GPTU1, TICK_SRC) = MOD_SRC_CLRR | MOD_SRC_SRE;
	uint32_t t = ++ticks;
	slip_step();
	if (smp.on && smp.lap) {
		unsigned int k = smp.slot;
		smp.slot = k + 1 == smp.lap ? 0 : k + 1;
		if ((smp.mask[k / 32] & (1u << (k % 32))) && convert(t))
			slip_start();
	}
	if (charge_pulse_tick(&pulse)) {
		level(pulse.level);
		if (!pulse.level) {
			off_at = t;
			off_seen = true;
		}
	}
}

int hal_charge_tick_start(void) {
	if (running)
		return 0;
	if (!ready) {
		hal_sem_init(&sem, 0);
		if (GPTU_CLC(GPTU1) & MOD_CLC_DISS)
			GPTU_CLC(GPTU1) = 1 << MOD_CLC_RMC_SHIFT;
		hz = measure();
		if (hz < HZ_MIN || hz > HZ_MAX) {
			hal_log(HAL_LOG_ERR, "charge tick: GPTU1 %u Hz against the STM", (unsigned int)hz);
			hz = 0;
			return -EIO;
		}
		hal_log(HAL_LOG_INFO, "charge tick: GPTU1 %u Hz", (unsigned int)hz);
		int ret = hal_irq_attach(TICK_IRQ, isr, NULL);
		if (ret < 0)
			return ret;
		ready = true;
	}
	reload =
	        0u - (uint32_t)(((uint64_t)hz * HAL_CHARGE_TICK_NUM + HAL_CHARGE_TICK_DEN * 500000u) /
	                        (HAL_CHARGE_TICK_DEN * 1000000u));
	timer_stop();
	GPTU_T2CON(GPTU1) = 0;
	GPTU_T2RCCON(GPTU1) = RELOAD_ON_OVERFLOW << GPTU_T2RCCON_T2AMRC0_SHIFT;
	GPTU_T2RC0(GPTU1) = reload;
	GPTU_T2(GPTU1) = reload;
	GPTU_SRSEL(GPTU1) = (GPTU_SRSEL(GPTU1) & ~GPTU_SRSEL_SSR6) | GPTU_SRSEL_SSR6_OUV_T2A;
	GPTU_SRC(GPTU1, TICK_SRC) = MOD_SRC_CLRR | MOD_SRC_SRE;
	ticks = 0;
	off_seen = false;
	slip = SLIP_NONE;
	smp.slot = 0;
	smp.tail = smp.head;
	running = true;
	hal_irq_enable(TICK_IRQ);
	GPTU_T012RUN(GPTU1) = GPTU_T012RUN_T2ASETR;
	return 0;
}

void hal_charge_tick_stop(void) {
	if (!running)
		return;
	hal_irqstate_t s = hal_irq_save();
	timer_stop();
	hal_irq_disable(TICK_IRQ);
	GPTU_SRC(GPTU1, TICK_SRC) = MOD_SRC_CLRR;
	pulse.on = false;
	smp.on = false;
	running = false;
	hal_irq_restore(s);
	hal_sem_post(&sem);
}

bool hal_charge_tick_wait(uint32_t *tick, uint32_t timeout_ms) {
	if (!ready)
		return false;
	bool ok = hal_sem_timedwait(&sem, timeout_ms);
	if (tick)
		*tick = ticks;
	return ok && running;
}

void hal_charge_tick_sampling(const uint32_t *mask, unsigned int lap, bool on) {
	hal_irqstate_t s = hal_irq_save();
	if (lap > HAL_CHARGE_LAP_MAX)
		lap = HAL_CHARGE_LAP_MAX;
	if (mask && lap != smp.lap) {
		smp.lap = lap;
		smp.slot = 0;
		for (unsigned int i = 0; i < sizeof(smp.mask) / sizeof(smp.mask[0]); i++)
			smp.mask[i] = i * 32 < lap ? mask[i] : 0;
	}
	smp.on = on && smp.lap;
	hal_irq_restore(s);
}

unsigned int hal_charge_tick_samples(struct hal_charge_sample *out, unsigned int max,
        unsigned int *lost) {
	unsigned int n = 0;
	hal_irqstate_t s = hal_irq_save();
	while (n < max && smp.tail != smp.head)
		out[n++] = smp.q[smp.tail++ % QUEUE];
	if (lost)
		*lost = smp.lost;
	smp.lost = 0;
	hal_irq_restore(s);
	return n;
}

uint32_t hal_charge_tick_hz(void) {
	return hz;
}

void hal_charge_pulse(unsigned int on, unsigned int off) {
	hal_irqstate_t s = hal_irq_save();
	if (on == 0 || !running) {
		pulse.on = false;
		level(false);
	} else {
		bool was = pulse.level, fresh = !pulse.on || on != pulse.on_ticks;
		if (fresh)
			off_seen = false;
		if (charge_pulse_set(&pulse, on, off) != was || fresh)
			level(pulse.level);
	}
	hal_irq_restore(s);
}

void hal_charge_pulse_form(bool off_first, unsigned int rest, unsigned int every) {
	hal_irqstate_t s = hal_irq_save();
	pulse.off_first = off_first;
	pulse.rest = (uint16_t)rest;
	pulse.every = (uint16_t)every;
	hal_irq_restore(s);
}

void hal_charge_pulse_stop(bool high) {
	hal_irqstate_t s = hal_irq_save();
	pulse.on = false;
	level(high);
	hal_irq_restore(s);
}

bool hal_charge_crash_stop(void) {
	bool high = hal_pmic_charge_uc_is_high();
	pulse.on = false;
	pulse.level = false;
	hal_pmic_charge_uc_crash_low();
	return high;
}

void hal_charge_pulse_state(struct hal_charge_pulse_state *out) {
	hal_irqstate_t s = hal_irq_save();
	out->running = pulse.on;
	out->level = pulse.level;
	out->since_off = off_seen ? ticks - off_at : UINT32_MAX;
	hal_irq_restore(s);
}
