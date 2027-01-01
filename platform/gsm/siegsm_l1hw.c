/* SPDX-License-Identifier: MIT */
/*
 * SieGSM's radio port (third_party/siegsm/include/siegsm/port/l1hw.h) on FW89: the TPU, RF and
 * AFC drivers of hal/, the DSP manager (platform/dsp.h), the board's EELITE and EEFULL regions,
 * its GPIOs and the power readings; the CPU governor is siegsm_cpu.c's. The port mirrors the
 * drivers one to one, so this file only forwards (doc/gsm.md).
 */
#include <errno.h>
#include <stddef.h>
#include <string.h>

#include <hal/afc.h>
#include <hal/dsp.h>
#include <hal/rf.h>
#include <hal/tpu.h>
#include <platform/cpu.h>
#include <platform/dsp.h>
#include <platform/power.h>
#include <siegsm/port/l1hw.h>

#include "eelite.h"
#include "eelite_copy.h"
#include "eeprom_region.h"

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
                       SAME(L1HW_RF_BRIGHT6PLA, HAL_RF_BRIGHT6PLA) &&
                       SAME(L1HW_RF_HD155155, HAL_RF_HD155155) &&
                       SAME(L1HW_RF_HD155165, HAL_RF_HD155165) &&
                       SAME(L1HW_RF_PMB6270, HAL_RF_PMB6270),
        "RF constants");
_Static_assert(sizeof(struct l1hw_rf_init_telegram) == sizeof(struct hal_rf_init_telegram) &&
                       SAME_FIELD(l1hw_rf_init_telegram, hal_rf_init_telegram, telegram) &&
                       SAME_FIELD(l1hw_rf_init_telegram, hal_rf_init_telegram, bytes) &&
                       SAME_FIELD(l1hw_rf_init_telegram, hal_rf_init_telegram, gap) &&
                       SAME_FIELD(l1hw_rf_init_telegram, hal_rf_init_telegram, again),
        "RF telegram layout");
_Static_assert(SAME(L1HW_AFC_START, HAL_AFC_START), "AFC start");

/* ---- TPU ---- */

void l1hw_sleep_client(uint32_t (*frames)(void), void (*slept)(uint32_t frames)) {
#ifdef CPU_SCCU_SLEEP
	cpu_sleep_client(frames, slept);
#else
	(void)frames;
	(void)slept;
#endif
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

enum l1hw_rf_tx_layout l1hw_rf_tx_layout(void) {
	return (enum l1hw_rf_tx_layout)hal_rf_tx_layout();
}

int16_t l1hw_rf_level_ref(void) {
	return hal_rf_level_ref();
}

uint16_t l1hw_rf_gain_initial(void) {
	return hal_rf_gain_initial();
}

unsigned int l1hw_rf_init_telegrams(struct l1hw_rf_init_telegram slots[L1HW_RF_INIT_TELEGRAMS]) {
	return hal_rf_init_telegrams((struct hal_rf_init_telegram *)slots);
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

bool l1hw_dsp_hung(void) {
	return dsp_is_hung();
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

/* ---- Calibration: the board's EELITE and EEFULL ---- */

_Static_assert(L1HW_CAL_INLINE_MAX == EELITE_INLINE_MAX, "EELITE inline blocks");

int l1hw_cal_eelite(uint32_t id, struct l1hw_cal_block *block) {
	struct eelite_block e;
	int ret = eelite_copy(id, &e);

	if (ret != 0)
		return ret;
	block->size = e.size;
	block->version = e.version;
	if (e.data == e.inline_data) {
		memcpy(block->inline_data, e.inline_data, sizeof(block->inline_data));
		block->data = block->inline_data;
	} else {
		block->data = e.data;
	}
	return 0;
}

int l1hw_cal_eefull(uint32_t id, uint8_t *buf, uint32_t max, uint32_t *len, uint8_t *version) {
	uint32_t start, size;

	if (!eeprom_region(false, &start, &size))
		return -ENOENT;
	const bool held = eeprom_hold();

	return eeprom_release(held,
	        eefull_read((const uint8_t *)(uintptr_t)start, size, id, buf, max, len, version));
}
