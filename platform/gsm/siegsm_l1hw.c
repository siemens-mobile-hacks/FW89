/* SPDX-License-Identifier: MIT */
/*
 * SieGSM's radio port (third_party/siegsm/include/siegsm/port/l1hw.h) on FW89: the TPU, RF and
 * AFC drivers of hal/, the DSP manager (platform/dsp.h), the board's EELITE and EEFULL regions,
 * its GPIOs and the power readings; the CPU governor is siegsm_cpu.c's. The port mirrors the
 * drivers one to one, so this file only forwards (doc/gsm.md).
 */
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/afc.h>
#include <hal/boot.h>
#include <hal/cfi.h>
#include <hal/dsp.h>
#include <hal/gpio.h>
#include <hal/rf.h>
#include <hal/tpu.h>
#include <platform/cpu.h>
#include <platform/dsp.h>
#include <platform/flashmap.h>
#include <platform/power.h>
#include <siegsm/port/l1hw.h>

#include "eefull_write.h"
#include "eelite.h"
#include "rf_detect.h"

#define SAME_FIELD(a, b, f) (offsetof(struct a, f) == offsetof(struct b, f))
/* The port's enums are distinct types with the drivers' values. */
#define SAME(a, b) ((long)(a) == (long)(b))

_Static_assert(SAME(L1HW_TPU_FRAME_TICKS, HAL_TPU_FRAME_TICKS) &&
                       SAME(L1HW_TPU_MAX_EVENTS, HAL_TPU_MAX_EVENTS) &&
                       SAME(L1HW_TPU_RAMP_STEPS, HAL_TPU_RAMP_STEPS) &&
                       SAME(L1HW_TPU_ADVANCE, HAL_TPU_ADVANCE) &&
                       SAME(L1HW_TPU_CODON_OFF, HAL_TPU_CODON_OFF),
        "TPU constants");
_Static_assert(sizeof(struct l1hw_tpu_event) == sizeof(struct hal_tpu_event) &&
                       SAME_FIELD(l1hw_tpu_event, hal_tpu_event, op) &&
                       SAME_FIELD(l1hw_tpu_event, hal_tpu_event, group) &&
                       SAME_FIELD(l1hw_tpu_event, hal_tpu_event, tick) &&
                       SAME_FIELD(l1hw_tpu_event, hal_tpu_event, triggers),
        "TPU event layout");
_Static_assert(SAME(L1HW_RF_CHANNELS, HAL_RF_CHANNELS) && SAME(L1HW_RF_BANDS, HAL_RF_BANDS) &&
                       SAME(L1HW_RF_GSM850, HAL_RF_GSM850) &&
                       SAME(L1HW_RF_INIT_TELEGRAMS, HAL_RF_INIT_TELEGRAMS) &&
                       SAME(L1HW_RF_AM_LOOP_PAIRS, HAL_RF_AM_LOOP_PAIRS) &&
                       SAME(L1HW_RF_MODE_MONITOR, HAL_RF_MODE_MONITOR) &&
                       SAME(L1HW_RF_HD155153NP, HAL_RF_HD155153NP) &&
                       SAME(L1HW_RF_BRIGHT6PLA, HAL_RF_BRIGHT6PLA),
        "RF constants");
_Static_assert(sizeof(struct l1hw_rf_init_telegram) == sizeof(struct hal_rf_init_telegram) &&
                       SAME_FIELD(l1hw_rf_init_telegram, hal_rf_init_telegram, telegram) &&
                       SAME_FIELD(l1hw_rf_init_telegram, hal_rf_init_telegram, bytes) &&
                       SAME_FIELD(l1hw_rf_init_telegram, hal_rf_init_telegram, gap) &&
                       SAME_FIELD(l1hw_rf_init_telegram, hal_rf_init_telegram, again),
        "RF telegram layout");
_Static_assert(SAME(L1HW_AFC_START, HAL_AFC_START), "AFC start");
_Static_assert(SAME(L1HW_DSP_PIPE_RESERVED, DSP_PIPE_RESERVED) &&
                       SAME(L1HW_DSP_PIPE_CONFIG, DSP_PIPE_CONFIG) &&
                       SAME(L1HW_DSP_PIPE_PCM, DSP_PIPE_PCM),
        "DSP pipes");
_Static_assert(L1HW_CAL_INLINE_MAX == EELITE_INLINE_MAX, "EELITE inline blocks");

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

void l1hw_tpu_start(void) {
	hal_tpu_start();
}

/* A burst on the air ends as its window says: the TPU takes the closed groups over at the frame's end. */
void l1hw_tpu_stop(void) {
	if (hal_tpu_crash_stop())
		hal_msleep(2 * 5);
	hal_tpu_stop();
}

void l1hw_tpu_publish(
        unsigned int bank, const struct l1hw_tpu_event *events, size_t n, uint32_t groups) {
	hal_tpu_publish(bank, (const struct hal_tpu_event *)events, n, groups);
}

void l1hw_tpu_slot(unsigned int bank, unsigned int slot, uint32_t telegram, unsigned int bytes) {
	hal_tpu_slot(bank, slot, telegram, bytes);
}

void l1hw_tpu_slot_disable(unsigned int bank, unsigned int slot) {
	hal_tpu_slot_disable(bank, slot);
}

void l1hw_tpu_ramp(
        const uint16_t up[L1HW_TPU_RAMP_STEPS], const uint16_t down[L1HW_TPU_RAMP_STEPS]) {
	hal_tpu_ramp(up, down);
}

void l1hw_tpu_frame_ticks(uint32_t ticks) {
	hal_tpu_frame_ticks(ticks);
}

uint16_t l1hw_tpu_counter(void) {
	return hal_tpu_counter();
}

void l1hw_tpu_late_counts(uint32_t *frame, uint32_t *mid, uint32_t *commit) {
	hal_tpu_late_counts(frame, mid, commit);
}

void l1hw_tpu_first_late_mid(uint16_t *tick, uint16_t *scheduled) {
	hal_tpu_first_late_mid(tick, scheduled);
}

int l1hw_tpu_irq_attach(l1hw_irq_handler_t handler, void *arg, unsigned int priority) {
	return hal_tpu_irq_attach(handler, arg, priority);
}

void l1hw_tpu_irq_enable(bool enable) {
	hal_tpu_irq_enable(enable);
}

int l1hw_tpu_mid_irq_attach(l1hw_irq_handler_t handler, void *arg, unsigned int priority) {
	return hal_tpu_mid_irq_attach(handler, arg, priority);
}

void l1hw_tpu_mid_irq_tick(uint32_t tick) {
	hal_tpu_mid_irq_tick(tick);
}

void l1hw_tpu_mid_irq_enable(bool enable) {
	hal_tpu_mid_irq_enable(enable);
}

/* ---- RF, AFC ---- */

enum l1hw_rf_chip l1hw_rf_chip(void) {
	return (enum l1hw_rf_chip)hal_rf_chip();
}

struct l1hw_rf_channel l1hw_rf_channel(unsigned int index) {
	struct hal_rf_channel c = hal_rf_channel(index);

	return (struct l1hw_rf_channel){c.band, c.arfcn};
}

unsigned int l1hw_rf_index(uint8_t band, uint16_t arfcn) {
	return hal_rf_index(band, arfcn);
}

uint32_t l1hw_rf_receive(uint8_t band, uint16_t arfcn, unsigned int mode) {
	return hal_rf_receive(band, arfcn, mode);
}

uint32_t l1hw_rf_transmit(uint8_t band, uint16_t arfcn) {
	return hal_rf_transmit(band, arfcn);
}

uint32_t l1hw_rf_transmit_aux(void) {
	return hal_rf_transmit_aux();
}

unsigned int l1hw_rf_transmit_aux_bytes(void) {
	return hal_rf_transmit_aux_bytes();
}

uint32_t l1hw_rf_end(void) {
	return hal_rf_end();
}

uint32_t l1hw_rf_transmit_end(void) {
	return hal_rf_transmit_end();
}

uint16_t l1hw_rf_gain_initial(void) {
	return hal_rf_gain_initial();
}

enum l1hw_rf_tx_layout l1hw_rf_tx_layout(void) {
	return (enum l1hw_rf_tx_layout)hal_rf_tx_layout();
}

int16_t l1hw_rf_level_ref(void) {
	return hal_rf_level_ref();
}

uint32_t l1hw_rf_gain(uint16_t gain) {
	return hal_rf_gain(gain);
}

uint32_t l1hw_rf_gain_r2(uint8_t r2) {
	return hal_rf_gain_r2(r2);
}

void l1hw_rf_am_loop(const uint16_t pairs[L1HW_RF_AM_LOOP_PAIRS][2]) {
	hal_rf_am_loop(pairs);
}

unsigned int l1hw_rf_init_telegrams(struct l1hw_rf_init_telegram slots[L1HW_RF_INIT_TELEGRAMS]) {
	return hal_rf_init_telegrams((struct hal_rf_init_telegram *)slots);
}

static const struct fw89_board_region *region(const char *name);

/* The transceiver from the phone's calibration (D130), each time the radio starts: the stock
 * links one driver per build and can't tell (doc/hw/gsm-l1-rf-bright6pla.md facts 1, 23). */
int l1hw_rf_board_init(void) {
	const struct fw89_board_region *lite = region("EELITE"), *full = region("EEFULL");
	struct rf_detect d;

	rf_detect(lite ? (const uint8_t *)(uintptr_t)lite->start : NULL, lite ? lite->size : 0,
	        full ? (const uint8_t *)(uintptr_t)full->start : NULL, full ? full->size : 0, &d);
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

void l1hw_afc_init(void) {
	hal_afc_init();
}

void l1hw_afc_set(uint16_t value, bool enable) {
	hal_afc_set(value, enable);
}

/* ---- DSP ---- */

uint16_t l1hw_dsp_shared_get(unsigned int word) {
	return hal_dsp_shared_get(word);
}

void l1hw_dsp_shared_set(unsigned int word, uint16_t value) {
	hal_dsp_shared_set(word, value);
}

void l1hw_dsp_shared_read(unsigned int word, uint16_t *dst, size_t n) {
	hal_dsp_shared_read(word, dst, n);
}

void l1hw_dsp_shared_fill(unsigned int word, uint16_t value, size_t n) {
	hal_dsp_shared_fill(word, value, n);
}

void l1hw_dsp_flags_set(uint16_t flags) {
	hal_dsp_flags_set(flags);
}

void l1hw_dsp_flags_clear(uint16_t flags) {
	hal_dsp_flags_clear(flags);
}

uint16_t l1hw_dsp_flags(void) {
	return hal_dsp_flags();
}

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

bool l1hw_dsp_hung(void) {
	return dsp_is_hung();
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

/* ---- Calibration: the board's EELITE and EEFULL regions ---- */

static const struct fw89_board_region *region(const char *name) {
	for (size_t i = 0; i < fw89_board()->region_count; i++)
		if (strcmp(fw89_board()->regions[i].name, name) == 0)
			return &fw89_board()->regions[i];
	return NULL;
}

int l1hw_cal_eelite(uint32_t id, struct l1hw_cal_block *block) {
	const struct fw89_board_region *r = region("EELITE");
	struct eelite_block e;
	int ret;

	if (!r)
		return -ENOENT;
	ret = eelite_find((const uint8_t *)(uintptr_t)r->start, r->size, id, &e);
	if (ret != 0)
		return ret;
	block->size = e.size;
	block->version = e.version;
	memcpy(block->inline_data, e.inline_data, sizeof(block->inline_data));
	block->data = e.data == e.inline_data ? block->inline_data : e.data;
	return 0;
}

int l1hw_cal_eefull(uint32_t id, uint8_t *buf, uint32_t max, uint32_t *len, uint8_t *version) {
	const struct fw89_board_region *r = region("EEFULL");

	if (!r)
		return -ENOENT;
	return eefull_read((const uint8_t *)(uintptr_t)r->start, r->size, id, buf, max, len, version);
}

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
	const struct fw89_board_region *r = region("EEFULL");

	bool subrange = id == 5436u && offset == 0x12u && len == 2;
	bool learning = id == 5439u && offset == 0x34u && len == 16;

	if (!subrange && !learning)
		return -EINVAL;
	if (!fw89_board()->afc_save)
		return -EACCES;
	if (!r)
		return -ENOENT;
	uint32_t start = r->start;
	int err = flashmap_eeprom_hold(true);
	if (err)
		return ee_errno(err);
	/* Only the blocks as the stocks that write them have them: 5436 version 1 of 20 bytes (the
	 * E71's Bright 6PLA), 5439 version 1 of 0x5C (every board); the S66's 5436 is another block. */
	uint8_t buf[0x5C], version;
	uint32_t n;
	if (eefull_read((const uint8_t *)(uintptr_t)start, r->size, id, buf, sizeof(buf), &n,
	            &version) != 0 ||
	        version != 1 || n != (subrange ? 20u : 0x5Cu)) {
		flashmap_eeprom_hold(false);
		return -EINVAL;
	}
	struct eefull_ops ops = {ee_open, ee_word, ee_program, ee_close, &start};
	int op_err = 0;
	int ret = eefull_write(
	        (const uint8_t *)(uintptr_t)start, r->size, id, offset, data, len, &ops, &op_err);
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

/* ---- Sensors, clocks ---- */

int l1hw_battery_mv(int *mv) {
	struct power_battery bat;
	int ret = power_battery_read(&bat);

	if (ret == 0)
		*mv = bat.mv;
	return ret;
}

int l1hw_temperature_dk(int *dk) {
	struct power_temperature t = {0};
	int ret = power_temperature_read(&t);

	*dk = t.dk;
	return ret;
}

enum l1hw_temperature_status l1hw_temperature_status(void) {
	switch (power_temperature_status()) {
		case POWER_TEMP_OK:
			return L1HW_TEMP_OK;
		case POWER_TEMP_NO_CALIBRATION:
			return L1HW_TEMP_NO_CALIBRATION;
		default:
			return L1HW_TEMP_NO_TABLE;
	}
}

/* hal_dsp_clock() keeps the domain on the PLL while the DSP runs. The audio needs it there too:
 * on the oscillator, sound plays at a quarter of its speed. */
void l1hw_clock_ms_pll(bool on) {
	(void)on;
}
