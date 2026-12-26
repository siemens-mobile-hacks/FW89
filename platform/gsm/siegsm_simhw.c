/* SPDX-License-Identifier: MIT */
/* SieGSM's SIM line (third_party/siegsm/include/siegsm/port/simhw.h) on hal/sim. */
#include <stddef.h>

#include <hal/sim.h>
#include <siegsm/port/simhw.h>

#define SAME_FIELD(a, b, f) (offsetof(struct a, f) == offsetof(struct b, f))

_Static_assert(SIMHW_CLOCK_HZ == HAL_SIM_CLOCK_HZ && SIMHW_ETU_DEFAULT == HAL_SIM_ETU_DEFAULT &&
                       (int)SIMHW_RATE_372 == HAL_SIM_RATE_372 &&
                       (int)SIMHW_RATE_64 == HAL_SIM_RATE_64 &&
                       (int)SIMHW_RATE_32 == HAL_SIM_RATE_32,
        "SIM constants");
_Static_assert(sizeof(struct simhw_counters) == sizeof(struct hal_sim_counters) &&
                       SAME_FIELD(simhw_counters, hal_sim_counters, pending) &&
                       SAME_FIELD(simhw_counters, hal_sim_counters, tx_hist),
        "SIM counters");
_Static_assert(sizeof(struct simhw_diag) == sizeof(struct hal_sim_diag) &&
                       SAME_FIELD(simhw_diag, hal_sim_diag, supply) &&
                       SAME_FIELD(simhw_diag, hal_sim_diag, con),
        "SIM diagnostics");

void simhw_init(void) {
	hal_sim_init();
}

int simhw_activate(void) {
	return hal_sim_activate();
}

void simhw_inverse(bool inverse) {
	hal_sim_inverse(inverse);
}

void simhw_error_signal(bool on) {
	hal_sim_error_signal(on);
}

void simhw_rate(enum simhw_rate rate) {
	hal_sim_rate((enum hal_sim_rate)rate);
}

unsigned int simhw_rate_clocks(enum simhw_rate rate) {
	return hal_sim_rate_clocks((enum hal_sim_rate)rate);
}

unsigned int simhw_etu_us(void) {
	return hal_sim_etu_us();
}

int simhw_send(uint8_t byte, uint32_t timeout_us, bool answered) {
	return hal_sim_send(byte, timeout_us, answered);
}

int simhw_receive(uint8_t *byte, uint32_t timeout_us) {
	return hal_sim_receive(byte, timeout_us);
}

unsigned int simhw_parity_errors(void) {
	return hal_sim_parity_errors();
}

void simhw_counters(struct simhw_counters *out) {
	hal_sim_counters((struct hal_sim_counters *)out);
}

void simhw_lose_answers(unsigned int n) {
	hal_sim_lose_answers(n);
}

uint32_t simhw_stat(void) {
	return hal_sim_stat();
}

uint32_t simhw_ris(void) {
	return hal_sim_ris();
}

void simhw_diag(struct simhw_diag *out) {
	hal_sim_diag((struct hal_sim_diag *)out);
}

void simhw_clock_stop(bool high) {
	hal_sim_clock_stop(high);
}

void simhw_clock_start(void) {
	hal_sim_clock_start();
}

void simhw_off(void) {
	hal_sim_off();
}

int simhw_prepare_reset(void) {
	return hal_sim_prepare_reset();
}
