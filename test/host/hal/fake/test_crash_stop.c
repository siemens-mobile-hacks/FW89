/* SPDX-License-Identifier: MIT */
/*
 * hal/crash.h on a register file that logs every write that changes a register, in order: the
 * transmitter, the SIM, the charge gate (doc/hw/exit-crashlog.md facts 26-28); nothing is touched
 * when the drivers never ran, and no driver function that waits is called.
 * The same SIM register log checks normal power-off from a high clock stop.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <board.h>
#include <hal/adc.h>
#include <hal/charge_tick.h>
#include <hal/crash.h>
#include <hal/os.h>
#include <hal/rf.h>
#include <hal/pmic.h>
#include <hal/sim.h>
#include <hal/stm.h>
#include <hal/tpu.h>
#include <pmb887x.h>
#include <peripheral/pmic/D1094XX.h>

#include "../../lib/check.h"

#define REGS 2048
static struct {
	uint32_t addr, value, seen;
} reg[REGS];
static unsigned regs;

struct write {
	uint32_t addr, value;
};
static struct write log_[64];
static unsigned logged;

/* A module whose clock doesn't come back: DISS stays, and nothing else of it may be touched. */
static bool sim_dead;
static unsigned sim_reads;

/* Writes go through the pointer, so a change shows at the next access. */
static void settle(void) {
	for (unsigned i = 0; i < regs; i++) {
		if (sim_dead && reg[i].addr == SIM_BASE)
			reg[i].value |= MOD_CLC_DISS;
		if (reg[i].value != reg[i].seen) {
			reg[i].seen = reg[i].value;
			if (logged < 64)
				log_[logged++] = (struct write){reg[i].addr, reg[i].value};
		}
	}
}

volatile uint32_t *fake_mmio32(uint32_t addr) {
	settle();
	if (addr > SIM_BASE && addr < SIM_BASE + 0x100)
		sim_reads++;
	unsigned i = 0;
	while (i < regs && reg[i].addr != addr)
		i++;
	if (i == regs) {
		CHECK(regs < REGS);
		reg[regs++].addr = addr;
	}
	return &reg[i].value;
}

static void set(volatile uint32_t *r, uint32_t v) {
	*r = v;
	settle();
	logged = 0;
}

/* What the drivers link against: of it only the busy wait may run in a crash. */
static unsigned calls, delays;
static uint32_t sim_con_at_supply_update;
static bool sim_supply_inhibited;
static uint8_t sim_supply_readback;
void hal_udelay(uint32_t us) {
	(void)us;
	delays++;
	settle();
}
hal_irqstate_t hal_irq_save(void) {
	return 0;
}
void hal_irq_restore(hal_irqstate_t s) {
	(void)s;
}
void hal_msleep(uint32_t ms) {
	(void)ms;
	calls++;
}
void hal_log(enum hal_log_level l, const char *f, ...) {
	(void)l;
	(void)f;
	calls++;
}
int hal_irq_attach(int irq, hal_irq_handler_t h, void *a) {
	(void)irq;
	(void)h;
	(void)a;
	return calls++, 0;
}
int hal_irq_set_prio(int irq, int p) {
	(void)irq;
	(void)p;
	return calls++, 0;
}
void hal_irq_enable(int irq) {
	(void)irq;
	calls++;
}
void hal_irq_disable(int irq) {
	(void)irq;
	calls++;
}
void hal_sem_init(hal_sem_t *s, unsigned int v) {
	(void)s;
	(void)v;
	calls++;
}
void hal_sem_post(hal_sem_t *s) {
	(void)s;
	calls++;
}
bool hal_sem_timedwait(hal_sem_t *s, uint32_t ms) {
	(void)s;
	(void)ms;
	return calls++, false;
}
int hal_pmic_read(uint8_t r, uint8_t *v) {
	CHECK_INT(r, D1094XX_SUPPLY_ENABLE_1);
	CHECK(sim_supply_inhibited);
	*v = sim_supply_readback;
	return calls++, 0;
}
int hal_pmic_update(uint8_t r, uint8_t m, uint8_t v) {
	(void)r;
	(void)m;
	(void)v;
	sim_con_at_supply_update = SIM_CON;
	return calls++, -1;
}
int hal_pmic_inhibit_sim(void) {
	sim_supply_inhibited = true;
	return calls++, 0;
}
uint32_t hal_rf_end(void) {
	return calls++, 0;
}
enum hal_rf_tx_layout hal_rf_tx_layout(void) {
	return HAL_RF_TX_EL71;
}

unsigned int hal_rf_end_bytes(void) {
	return 1;
}
uint64_t hal_stm_us64(void) {
	return calls++, 0;
}
uint64_t hal_time_us(void) {
	return calls++, 0;
}
int hal_pmic_init(void) {
	return calls++, 0;
}
uint32_t hal_stm_us(void) {
	return calls++, 0;
}
int hal_adc_measure_irq(unsigned int ch, uint16_t *n, uint16_t *i) {
	(void)ch;
	(void)n;
	(void)i;
	return calls++, -1;
}
const struct fw89_board *fw89_board(void) {
	calls++;
	return NULL;
}

static void expect(const struct write *w, unsigned n) {
	settle();
	CHECK_INT(logged, n);
	for (unsigned i = 0; i < n && i < logged; i++) {
		CHECK_INT(log_[i].addr, w[i].addr);
		CHECK_INT(log_[i].value, w[i].value);
	}
	CHECK_INT(calls, 0);
	logged = calls = 0;
}

static const uint32_t gate = GPIO_BASE + 0x20 + FW89_GPIO_PM_CHARGE_UC * 4;

static void test_sim_power_off(void) {
	set(&SIM_CON, 0x246C);
	hal_sim_clock_stop(true);
	settle();
	logged = calls = delays = 0;
	CHECK(SIM_CON & SIM_CON_CLKHIGH);
	hal_sim_off();
	CHECK_INT(sim_con_at_supply_update, SIM_CON_SIMEN | SIM_CON_ERROFF);
	CHECK_INT(calls, 2);
	CHECK_INT(delays, 2);
	calls = 0;
	const struct write want[] = {
	        {SIM_BASE, 4u << MOD_CLC_RMC_SHIFT},
	        {SIM_BASE + 0x20, 0x106C}, /* UARTON off */
	        {SIM_BASE + 0x20, 0x104C}, /* SIMRST low */
	        {SIM_BASE + 0x20, 0x004C}, /* clock level low */
	        {SIM_BASE + 0x20, 0x0048}, /* SIMIOL off */
	        {SIM_BASE + 0x20, 0},
	        {SIM_BASE + 0x7C, SIM_ICR_ERR | SIM_ICR_IN | SIM_ICR_OK},
	        {SIM_BASE, (4u << MOD_CLC_RMC_SHIFT) | MOD_CLC_DISR},
	};
	expect(want, sizeof(want) / sizeof(want[0]));
}

static void test_sim_reset_inactive(void) {
	set(&SIM_CLC, (4u << MOD_CLC_RMC_SHIFT) | MOD_CLC_DISR);
	CHECK_INT(hal_sim_prepare_reset(), 0);
	CHECK_INT(calls, 2);
	CHECK_INT(sim_reads, 0);
	CHECK_INT(delays, 0);
	calls = 0;
	expect(NULL, 0);

	sim_supply_readback = D1094XX_SUPPLY_ENABLE_1_VSIMREGA_EN;
	CHECK_INT(hal_sim_prepare_reset(), -EIO);
	CHECK_INT(calls, 2);
	CHECK_INT(sim_reads, 0);
	CHECK_INT(delays, 0);
	calls = 0;
	expect(NULL, 0);
}

static void test_idle(void) {
	const uint32_t on = GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_HIGH;

	/* A crash before any driver ran: the modules' clocks off, the gate's pin not FW89's. */
	set(&TPU_CLC, MOD_CLC_DISR | MOD_CLC_DISS);
	set(&SIM_CLC, MOD_CLC_DISR | MOD_CLC_DISS);
	set(fake_mmio32(gate), on);
	CHECK_INT(hal_crash_stop(), 0);
	expect(NULL, 0);

	/* The clocks on, layer 1 stopped (hal_tpu_stop()), no card: still nothing. */
	set(&TPU_CLC, 1u << MOD_CLC_RMC_SHIFT);
	set(&TPU_PARAM, 0);
	set(&TPU_TGER, 0x80100007u);
	set(&SIM_CLC, 4u << MOD_CLC_RMC_SHIFT);
	CHECK_INT(hal_crash_stop(), 0);
	expect(NULL, 0);
}

static void test_busy(void) {
	/* A crash in a call, in a charge pulse, with the card powered. */
	set(&TPU_CLC, 1u << MOD_CLC_RMC_SHIFT);
	set(&TPU_TGER, 0x80100007u);
	set(&SIM_CLC, 4u << MOD_CLC_RMC_SHIFT);
	set(&TPU_PARAM, TPU_PARAM_TINI | TPU_PARAM_FDIS);
	set(&TPU_FADE, 0x700);
	set(&SIM_CON, 0x246C | SIM_CON_CLKHIGH);
	hal_pmic_charge_uc_high();
	settle();
	logged = calls = delays = 0;
	CHECK_INT(hal_crash_stop(), HAL_CRASH_RADIO | HAL_CRASH_SIM | HAL_CRASH_CHARGE);
	const struct write want[] = {
	        {TPU_BASE + 0x44, HAL_TPU_GROUP(31)}, /* TGER: no transmit group any more */
	        {TPU_BASE + 0x5C, TPU_PARAM_TINI},    /* PARAM: the counter runs on, FDIS clear */
	        {TPU_BASE + 0x60, 0},                 /* FADE */
	        {SIM_BASE + 0x20, 0x146C},            /* UARTON off */
	        {SIM_BASE + 0x20, 0x144C},            /* SIMRST low */
	        {SIM_BASE + 0x20, 0x044C},            /* CLKHIGH clear */
	        {SIM_BASE + 0x20, 0x004C},            /* the clock off */
	        {SIM_BASE + 0x20, 0x0048},            /* the I/O line off */
	        {gate, GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_LOW},
	};
	expect(want, sizeof(want) / sizeof(want[0]));
	CHECK_INT(delays, 2);

	/* The usual state with a card in use: its clock stopped at a level, and the module's with it. */
	set(&SIM_CON, 0x246C);
	hal_sim_clock_start();
	hal_sim_clock_stop(true);
	settle();
	CHECK(SIM_CLC & MOD_CLC_DISR);
	SIM_CLC |= MOD_CLC_DISS;
	settle();
	logged = calls = 0;
	CHECK(hal_sim_crash_off());
	const struct write stopped[] = {
	        {SIM_BASE, 4u << MOD_CLC_RMC_SHIFT}, /* the module's clock on */
	        {SIM_BASE + 0x20, 0x106C},           /* UARTON off, CLKHIGH was set */
	        {SIM_BASE + 0x20, 0x104C},           /* SIMRST low */
	        {SIM_BASE + 0x20, 0x004C},           /* CLKHIGH clear */
	        {SIM_BASE + 0x20, 0x0048},           /* the I/O line off */
	};
	expect(stopped, sizeof(stopped) / sizeof(stopped[0]));

	/* Its clock doesn't come: an end, and no access that could block the bus. */
	set(&SIM_CON, 0x246C);
	hal_sim_clock_start();
	hal_sim_clock_stop(false);
	sim_dead = true;
	settle();
	calls = sim_reads = 0;
	CHECK(!hal_sim_crash_off());
	CHECK_INT(sim_reads, 0);
	sim_dead = false;
	calls = 0;
	set(&SIM_CLC, 4u << MOD_CLC_RMC_SHIFT);
	set(&SIM_CON, 0x0048);

	/* The next pulse doesn't come: the pulses are off. */
	struct hal_charge_pulse_state st;
	hal_charge_pulse_state(&st);
	CHECK(!st.running && !st.level);
	/* Again (a fault in the panic path): nothing is switched on. */
	CHECK_INT(hal_crash_stop(), HAL_CRASH_RADIO | HAL_CRASH_SIM);
	expect(NULL, 0);

	/* A hang's report without a place in EXIT returns to the running phone: its charging can't raise
	   the gate again, by neither way. */
	hal_pmic_charge_uc_high();
	settle();
	CHECK(!(*fake_mmio32(gate) & GPIO_DATA_HIGH));
	CHECK(!hal_pmic_charge_uc_is_high());
	hal_charge_pulse_stop(true);
	settle();
	CHECK(!(*fake_mmio32(gate) & GPIO_DATA_HIGH));
	for (unsigned i = 0; i < logged; i++)
		CHECK(log_[i].addr != gate || !(log_[i].value & GPIO_DATA_HIGH));
}

/* Each from a reset: a crash holds the gate low until the next. */
static void run(void (*test)(void)) {
	int status;
	fflush(NULL);
	pid_t pid = fork();
	if (pid == 0) {
		test();
		_exit(failures != 0);
	}
	CHECK(waitpid(pid, &status, 0) == pid && status == 0);
}

int main(void) {
	run(test_idle);
	run(test_busy);
	run(test_sim_power_off);
	run(test_sim_reset_inactive);
	return check_result("test_crash_stop");
}

void hal_light_crash_off(void) {
}
