/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD's three transceivers (doc/hw/gsm-l1-sgold.md, "The windows" to "Supplies", "Receive
 * gain"): the HD155155, the HD155165BP and the PMB6270. Every stock has the PMB6270's driver and
 * one of the Hitachi ones, and takes the first when HW_DET_RF_TYPE is high.
 */
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/rf.h>
#include <hal/sgold.h>
#include <hal/tpu.h>

#include "rf_internal.h"

#define PIN_RF_TYPE 71u
#define PIN_RF2_EN  50u
#define PIN_ANTENNA 48u

static enum hal_rf_chip chip = HAL_RF_HD155155;

void hal_rf_select(enum hal_rf_chip c, unsigned int subrange) {
	(void)subrange;
	chip = c;
}

enum hal_rf_chip hal_rf_chip(void) {
	return chip;
}

#define PMB (chip == HAL_RF_PMB6270)

/* ---- The PMB6270: 24 bits, the register in bits 3:0 ---- */

#define PMB_ON       (3u << 15)
#define PMB_TRANSMIT (1u << 18)

/* Its synthesiser runs at 4 times a low band's frequency and twice a high band's, in units of
 * 26 MHz / 2^23, rounded down. */
static uint32_t pmb_word(uint8_t band, uint16_t arfcn, bool transmit) {
	uint32_t units = rf_downlink_units(band, arfcn) - (transmit ? rf_duplex_units(band) : 0);

	return (uint32_t)(((uint64_t)units * 400000u << 23) / 26000000u);
}

static uint32_t pmb_first(uint8_t band, uint16_t arfcn, bool transmit) {
	return (pmb_word(band, arfcn, transmit) & 0xFFFFFu) << 4;
}

static uint32_t pmb_second(uint8_t band, uint16_t arfcn, bool transmit) {
	static const uint8_t SEL[2][HAL_RF_BANDS] = {{0, 2, 3, 0}, {5, 6, 7, 5}};
	uint32_t n = pmb_word(band, arfcn, transmit);

	return 2u | (n >> 20 & 7u) << 4 | (n >> 23 & 0xFFu) << 7 | PMB_ON |
	       (transmit ? PMB_TRANSMIT : 0) | (uint32_t)SEL[transmit][band] << 19;
}

/* ---- Telegrams ---- */

/* No phone with the PMB6270 has GSM 850, and its codes there aren't known. */
static bool tunes(uint8_t band, uint16_t arfcn) {
	return rf_downlink_units(band, arfcn) != 0 && !(PMB && band == HAL_RF_GSM850);
}

/* The SGOLD stocks' tables have GSM 900's band code for GSM 850, where the EL71's has 0. */
static uint32_t gsm850_code(uint8_t band) {
	return band == HAL_RF_GSM850 ? 1u << 3 : 0;
}

uint32_t hal_rf_receive(uint8_t band, uint16_t arfcn, unsigned int mode) {
	if (!tunes(band, arfcn))
		return hal_rf_end();
	return PMB ? pmb_first(band, arfcn, false)
	           : rf_hitachi_receive(band, arfcn, mode, chip == HAL_RF_HD155165) | gsm850_code(band);
}

uint32_t hal_rf_transmit(uint8_t band, uint16_t arfcn) {
	if (!tunes(band, arfcn))
		return hal_rf_end();
	return PMB ? pmb_first(band, arfcn, true)
	           : rf_hitachi_transmit(band, arfcn, chip == HAL_RF_HD155165) | gsm850_code(band);
}

uint32_t hal_rf_second(uint8_t band, uint16_t arfcn, bool transmit) {
	if (PMB)
		return tunes(band, arfcn) ? pmb_second(band, arfcn, transmit) : hal_rf_end();
	return chip == HAL_RF_HD155155 && !transmit ? 0x000602u : 0;
}

uint32_t hal_rf_transmit_aux(void) {
	return PMB ? 0x000004u : 0x03u;
}

unsigned int hal_rf_transmit_aux_bytes(void) {
	return PMB ? 3 : 1;
}

uint32_t hal_rf_end(void) {
	return PMB ? 0x0048B2u : 0x04u;
}

unsigned int hal_rf_end_bytes(void) {
	return PMB ? 3 : 1;
}

#define GAIN_AMPLIFIER 0x80u
#define GAIN_STAGE     0x40u
#define HITACHI_STEPS  41u
#define PMB_STEPS      14u

uint32_t hal_rf_gain_in(uint8_t band, uint16_t gain) {
	unsigned int step = HAL_RF_GAIN_STEP(gain);

	if (PMB) {
		step = step < PMB_STEPS ? step : PMB_STEPS - 1u;
		return 0x000804u | (gain & GAIN_STAGE ? 0x2000u : 0) | (gain & GAIN_AMPLIFIER ? 0x10u : 0) |
		       (step + (step < 8u ? 0u : 2u)) << 5;
	}
	bool low = (band == HAL_RF_GSM900 || band == HAL_RF_GSM850) && chip == HAL_RF_HD155155;
	uint32_t off = gain & GAIN_AMPLIFIER ? 0 : low ? 0x0200u : 0x0400u;

	step = step < HITACHI_STEPS ? step : HITACHI_STEPS - 1u;
	return 2u | (step + 5u) << 3 | off;
}

unsigned int hal_rf_gain_bytes(void) {
	return PMB ? 3 : 2;
}

uint16_t hal_rf_gain_initial(void) {
	return PMB ? GAIN_AMPLIFIER | 6u : GAIN_AMPLIFIER | 20u;
}

enum hal_rf_tx_layout hal_rf_tx_layout(void) {
	return HAL_RF_TX_EL71;
}

/* The gain rule's reference, and the monitor level it gives -60 dBm at the start-up gain. */
int16_t hal_rf_level_ref(void) {
	return 225;
}

struct init {
	uint32_t telegram;
	uint8_t bytes, gap;
};

unsigned int hal_rf_init_telegrams(struct hal_rf_init_telegram slots[HAL_RF_INIT_TELEGRAMS]) {
	static const struct init HD155155[] = {{0x000001, 3, 0}, {0x007345, 3, 0}, {0x00500D, 3, 0},
	        {0x0186, 2, 0}, {0x004C4E, 3, 0}, {0x011256, 3, 0}, {0x001E, 2, 0}, {0x07, 1, 2}};
	static const struct init HD155165[] = {{0x0C, 1, 0}, {0x000005, 3, 0}, {0x00500D, 3, 0},
	        {0x000006, 3, 0}, {0xFC4C4E, 3, 0}, {0x0110D6, 3, 0}, {0x00001E, 3, 0},
	        {0x000108, 3, 0}, {0x000108, 3, 0}, {0x0007, 2, 0}};
	static const struct init PMB6270[] = {{0x000406, 3, 0}, {0x000208, 3, 0}, {0x040ECA, 3, 0},
	        {0x00211C, 3, 0}, {0x84010E, 3, 0}, {0x77801E, 3, 0}, {0x13B130, 3, 0},
	        {0x0048B2, 3, 0}, {0x0008C4, 3, 0}, {0x0048B2, 3, 0}};
	const struct init *t = PMB ? PMB6270 : chip == HAL_RF_HD155165 ? HD155165 : HD155155;
	unsigned int n = chip == HAL_RF_HD155155 ? 8 : 10;

	/* As the stocks, with every RF initialisation: also after each deep sleep. */
	hal_tpu_strobe(!PMB);
	for (unsigned int i = 0; i < n; i++)
		slots[i] =
		        (struct hal_rf_init_telegram){t[i].telegram, t[i].bytes, t[i].gap, t[i].telegram};
	return n;
}

/* ---- Pins and supplies ---- */

void hal_rf_detect(void) {
	hal_gpio_config(PIN_ANTENNA, HAL_GPIO_MANUAL);
	hal_gpio_config(PIN_RF_TYPE, HAL_GPIO_MANUAL);
	hal_msleep(1);
	chip = hal_gpio_read(PIN_RF_TYPE)  ? HAL_RF_PMB6270
	       : fw89_board()->rf_hd155165 ? HAL_RF_HD155165
	                                   : HAL_RF_HD155155;
}

int hal_rf_board_init(void) {
	/* T_OUT2, T_OUT3, T_OUT8, the strobe, and the amplifier's enable. */
	static const uint8_t PINS[] = {45, 46, 51, 56, 43};

	for (unsigned int i = 0; i < sizeof(PINS); i++)
		hal_gpio_config(PINS[i], HAL_GPIO_OUT_ALT(0));

	hal_gpio_config(PIN_RF2_EN, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT);
	if (chip == HAL_RF_HD155165)
		hal_gpio_write(PIN_RF2_EN, true);

	int ret = hal_sgold_pmic_rf(true, !PMB);

	(void)hal_rf_board_power(true);
	hal_udelay(1000);
	if (ret < 0)
		hal_rf_board_stop();
	return ret;
}

bool hal_rf_antenna(void) {
	return hal_gpio_read(PIN_ANTENNA);
}

void hal_rf_board_stop(void) {
	hal_gpio_config(PIN_RF2_EN, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT);
	(void)hal_sgold_pmic_rf(false, !PMB);
}

/* The second supply goes with the receiver in the PMB6270's driver only. The HD155155's never has it on,
 * the HD155165BP's always. */
bool hal_rf_board_power(bool on) {
	if (!PMB)
		return false;
	hal_gpio_write(PIN_RF2_EN, on);
	return true;
}
