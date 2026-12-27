/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD's part of SieGSM's radio port (siegsm_l1hw.c has what the SGOLD2 shares;
 * doc/hw/gsm-l1-sgold.md): layer 1's own DSP pipe (platform/dsp/sgold_l1.c), the transceiver by its
 * strap.
 */
#include <errno.h>
#include <stdio.h>

#include <board.h>
#include <hal/rf.h>
#include <hal/tpu.h>
#include <platform/cpu.h>
#include <platform/dsp.h>
#include <siegsm/port/l1hw.h>

/* ---- TPU, RF ---- */

/* Without a client the phone doesn't sleep while layer 1 runs (cpu_sleep_radio()). */
void l1hw_sleep_client(uint32_t (*frames)(void), void (*slept)(uint32_t frames)) {
	(void)frames;
	(void)slept;
}

void l1hw_tpu_init(uint32_t ticks) {
	hal_tpu_init(ticks);
	if (hal_rf_chip() == HAL_RF_PMB6270)
		hal_tpu_strobe_low();
}

int l1hw_rf_board_init(void) {
	cpu_sleep_radio(true);
	int ret = hal_rf_board_init();
	if (ret < 0)
		cpu_sleep_radio(false);
	return ret;
}

void l1hw_rf_board_stop(void) {
	hal_rf_board_stop();
	cpu_sleep_radio(false);
}

bool l1hw_rf_board_power(bool on) {
	return hal_rf_board_power(on);
}

uint32_t l1hw_rf_second(uint8_t band, uint16_t arfcn, bool transmit) {
	return hal_rf_second(band, arfcn, transmit);
}

uint32_t l1hw_rf_gain(uint8_t band, uint16_t gain) {
	return hal_rf_gain_in(band, gain);
}

bool l1hw_rf_dummy_by_driver(void) {
	return fw89_board()->rf_dummy_by_driver;
}

unsigned int l1hw_rf_gain_bytes(void) {
	return hal_rf_gain_bytes();
}

/* ---- DSP ---- */

/* Layer 1's first call: its DSP commands depend on the transceiver already. */
int l1hw_dsp_init(void) {
	static const char *const names[] = {[HAL_RF_HD155155] = "hd155155",
	        [HAL_RF_HD155165] = "hd155165bp",
	        [HAL_RF_PMB6270] = "pmb6270"};
	int ret = dsp_init();

	hal_rf_detect();
	printf("telephony: rf %s, dsp %d\n", names[hal_rf_chip()], ret);
	return ret;
}

int l1hw_dsp_command(enum l1hw_dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n) {
	return dsp_l1_command((enum dsp_pipe)pipe, id, params, n);
}

int l1hw_dsp_irq_send(enum l1hw_dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n) {
	return dsp_irq_send((enum dsp_pipe)pipe, id, params, n);
}

bool l1hw_dsp_irq_pending(enum l1hw_dsp_pipe pipe) {
	return dsp_irq_pending((enum dsp_pipe)pipe);
}

int l1hw_dsp_irq_reply(enum l1hw_dsp_pipe pipe) {
	return dsp_irq_reply((enum dsp_pipe)pipe);
}

int l1hw_dsp_power_hold(void) {
	return dsp_power_hold();
}

void l1hw_dsp_power_release(void) {
	dsp_power_release();
}

bool l1hw_dsp_idle_ok(void) {
	return dsp_l1_alone();
}

bool l1hw_dsp_rest(bool rest) {
	return dsp_l1_rest(rest);
}

/* FW89's only DSP code here, the recorder (platform/dsp/sgold_mic.c), has its own place in the DSP and
 * its shared words, 22D-40E, behind layer 1's last, 219: nobody shares the DSP's memory with a channel. */
void l1hw_dsp_xram_claim(void) {
}
void l1hw_dsp_xram_release(void) {
}
void l1hw_dsp_staging_claim(void) {
}
void l1hw_dsp_staging_release(void) {
}
bool l1hw_dsp_staging_busy(void) {
	return false;
}

/* No block of the SGOLD's EEPROM is written. */
int l1hw_cal_eefull_write(uint32_t id, uint32_t offset, const uint8_t *data, uint32_t len) {
	(void)id;
	(void)offset;
	(void)data;
	(void)len;
	return -EACCES;
}

/* ---- Board ---- */

bool l1hw_agc_enabled(void) {
	return true;
}

bool l1hw_antenna_detect(void) {
	return hal_rf_antenna();
}

bool l1hw_tx_second_set(void) {
	return false;
}

void l1hw_clock_ms_pll(bool on) {
	(void)on;
}
