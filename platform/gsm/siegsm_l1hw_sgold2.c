/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD2's part of SieGSM's radio port (siegsm_l1hw.c has what the SGOLD shares): the DSP
 * manager (platform/dsp.h), the transceiver found from the phone's calibration, the board's EELITE
 * and EEFULL regions and its GPIOs.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/cfi.h>
#include <hal/dsp.h>
#include <hal/gpio.h>
#include <hal/rf.h>
#include <hal/tpu.h>
#include <platform/cpu.h>
#include <platform/dsp.h>
#include <platform/flashmap.h>
#include <siegsm/port/l1hw.h>

#include "eefull_write.h"
#include "eelite.h"
#include "eeprom_region.h"
#include "rf_detect.h"

#define SAME(a, b) ((long)(a) == (long)(b))

_Static_assert(SAME(L1HW_DSP_PIPE_RESERVED, DSP_PIPE_RESERVED) &&
                       SAME(L1HW_DSP_PIPE_CONFIG, DSP_PIPE_CONFIG) &&
                       SAME(L1HW_DSP_PIPE_PCM, DSP_PIPE_PCM),
        "DSP pipes");

/* ---- TPU ---- */

void l1hw_sleep_client(uint32_t (*frames)(void), void (*slept)(uint32_t frames)) {
#ifdef CPU_SCCU_SLEEP
	cpu_sleep_client(frames, slept);
#else
	(void)frames;
	(void)slept;
#endif
}

void l1hw_tpu_init(uint32_t ticks) {
	hal_tpu_init(ticks);
}

/* ---- RF ---- */

uint32_t l1hw_rf_gain(uint8_t band, uint16_t gain) {
	(void)band;
	return hal_rf_gain(gain);
}

uint32_t l1hw_rf_gain_r2(uint8_t r2) {
	return hal_rf_gain_r2(r2);
}

void l1hw_rf_am_loop(const uint16_t pairs[L1HW_RF_AM_LOOP_PAIRS][2]) {
	hal_rf_am_loop(pairs);
}

uint32_t l1hw_rf_transmit_end(void) {
	return hal_rf_transmit_end();
}

/* The transceiver from the phone's calibration (D130), each time the radio starts: the stock
 * links one driver per build and can't tell (doc/hw/gsm-l1-rf-bright6pla.md facts 1, 23). */
int l1hw_rf_board_init(void) {
	uint32_t lite, lite_size, full, full_size;
	struct rf_detect d;

	eeprom_region(true, &lite, &lite_size);
	eeprom_region(false, &full, &full_size);
	rf_detect((const uint8_t *)(uintptr_t)lite, lite_size, (const uint8_t *)(uintptr_t)full,
	        full_size, &d);
	hal_rf_select(d.chip, d.start);
	/* Once per radio start: the transceiver, why, and the Bright's sub-ranges. */
	if (d.chip == HAL_RF_BRIGHT6PLA)
		printf("telephony: rf bright6pla (%s) subrange start=%u calibrated=%u range=%u-%u\n",
		        rf_detect_why_name(d.why), d.start, d.calibrated, d.low, d.high);
	else
		printf("telephony: rf hd155153np (%s)\n", rf_detect_why_name(d.why));
#ifdef CPU_SCCU_SLEEP
	cpu_sleep_radio(true);
#endif
	int ret = hal_rf_board_init();
#ifdef CPU_SCCU_SLEEP
	if (ret < 0)
		cpu_sleep_radio(false);
#endif
	return ret;
}

void l1hw_rf_subrange_set(uint8_t subrange) {
	hal_rf_select(hal_rf_chip(), subrange);
}

void l1hw_rf_board_stop(void) {
	hal_rf_board_stop();
#ifdef CPU_SCCU_SLEEP
	cpu_sleep_radio(false);
#endif
}

bool l1hw_rf_board_power(bool on) {
	return hal_rf_board_power(on);
}

/* ---- DSP ---- */

int l1hw_dsp_init(void) {
	return dsp_init();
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

/* The clock stays on while layer 1 holds the DSP; the sleep between paging blocks gates it. */
bool l1hw_dsp_rest(bool rest) {
	(void)rest;
	return false;
}

void l1hw_dsp_xram_claim(void) {
	dsp_xram_claim();
}

void l1hw_dsp_xram_release(void) {
	dsp_xram_release();
}

void l1hw_dsp_staging_claim(void) {
	dsp_staging_claim();
}

void l1hw_dsp_staging_release(void) {
	dsp_staging_release();
}

bool l1hw_dsp_staging_busy(void) {
	return dsp_staging_busy();
}

/* ---- Writing the calibration ---- */

static int ee_open(void *ctx, const struct eefull_range *r, unsigned n) {
	uint32_t start = *(const uint32_t *)ctx;
	struct flashmap_range fr[EEFULL_WINDOW_MAX];

	if (n > EEFULL_WINDOW_MAX)
		return HAL_CFI_ERR_PARAM;
	for (unsigned i = 0; i < n; i++)
		fr[i] = (struct flashmap_range){start + r[i].off, r[i].len};
	return flashmap_eeprom_open(fr, n);
}

static int ee_word(void *ctx, uint32_t off, uint16_t value) {
	return flashmap_eeprom_word(*(const uint32_t *)ctx + off, value);
}

static int ee_program(void *ctx, uint32_t off, const uint8_t *src, uint32_t len) {
	return flashmap_eeprom_program(*(const uint32_t *)ctx + off, src, len);
}

static int ee_close(void *ctx) {
	(void)ctx;
	return flashmap_eeprom_close();
}

static int ee_errno(int err) {
	return err == HAL_CFI_ERR_PARAM ? -EINVAL : err == HAL_CFI_ERR_REFUSED ? -EACCES : -EIO;
}

/*
 * A new copy of an EEFULL block the stock's way (eefull_write.h): only 5436's sub-range (+0x12, 2
 * bytes, D130) and 5439's learning sums (+0x34, 16 bytes, D137) are allowed, in the ELKA and the
 * S75's SG layout. Planned and written with the data region held (EEFULL shares its
 * read-while-write partition), then read back. The HAL's window refuses any byte outside the new
 * record and the old copy's state word.
 */
int l1hw_cal_eefull_write(uint32_t id, uint32_t offset, const uint8_t *data, uint32_t len) {
	bool subrange = id == 5436u && offset == 0x12u && len == 2;
	bool learning = id == 5439u && offset == 0x34u && len == 16;

	if (!subrange && !learning)
		return -EINVAL;
	uint32_t start, size;
	if (!eeprom_region(false, &start, &size))
		return -ENOENT;
	int err = flashmap_eeprom_hold(true);
	if (err)
		return ee_errno(err);
	/* Only the blocks as the stocks that write them have them: 5436 version 1 of 20 bytes (the
	 * E71's Bright 6PLA), 5439 version 1 of 0x5C (every board); the S66's 5436 is another block. */
	uint8_t buf[0x5C], version;
	uint32_t n;
	if (eefull_read((const uint8_t *)(uintptr_t)start, size, id, buf, sizeof(buf), &n, &version) !=
	                0 ||
	        version != 1 || n != (subrange ? 20u : 0x5Cu)) {
		flashmap_eeprom_hold(false);
		return -EINVAL;
	}
	struct eefull_ops ops = {ee_open, ee_word, ee_program, ee_close, &start};
	int op_err = 0;
	int ret = eefull_write(
	        (const uint8_t *)(uintptr_t)start, size, id, offset, data, len, &ops, &op_err);
	if (op_err)
		ret = ee_errno(op_err);
	else if (ret == 1)
		ret = 0;
	flashmap_eeprom_hold(false);
	return ret;
}

/* ---- Board ---- */

bool l1hw_agc_enabled(void) {
	return !fw89_board_is(FW89_PHONE_S68);
}

bool l1hw_antenna_detect(void) {
#ifdef FW89_GPIO_RF_ANT_DET
	return fw89_board_has_gpio(FW89_GPIO_RF_ANT_DET) && hal_gpio_read(FW89_GPIO_RF_ANT_DET);
#else
	return false;
#endif
}

/* The slider's state 1 (doc/hw/keypad.md fact 15): SW1 (pin 99) high, SW2 (pin 39) low. */
bool l1hw_tx_second_set(void) {
#if defined(FW89_GPIO_OPEN_CLOSE_SW1) && defined(FW89_GPIO_OPEN_CLOSE_SW2)
	return fw89_board_has_gpio(FW89_GPIO_OPEN_CLOSE_SW1) &&
	       fw89_board_has_gpio(FW89_GPIO_OPEN_CLOSE_SW2) &&
	       hal_gpio_read(FW89_GPIO_OPEN_CLOSE_SW1) && !hal_gpio_read(FW89_GPIO_OPEN_CLOSE_SW2);
#else
	return false;
#endif
}

/* hal_dsp_clock() keeps the domain on the PLL while the DSP runs. The audio needs it there too:
 * on the oscillator, sound plays at a quarter of its speed. */
void l1hw_clock_ms_pll(bool on) {
	(void)on;
}
