/* SPDX-License-Identifier: MIT */
/*
 * Bright 6PLA telegrams (doc/hw/gsm-l1-rf-bright6pla.md): register << 20 | value, MSB first. The
 * channel telegram carries the synthesiser frequency itself, the downlink to receive and the
 * uplink to transmit (fact 6); the gain telegram is the top 16 bits (fact 7); the init telegrams
 * are the E71 stock's default table with the AFC sub-range in R7 and the AM loop's pairs in R5
 * sub-registers 3-6 (facts 8-10).
 */
#include <stddef.h>
#include <stdint.h>

#include <hal/rf.h>

#include "rf_internal.h"

#define REG(r) ((uint32_t)(r) << 20)

#define R1_BAND(b)  ((uint32_t)(b) << 18)
#define R1_FREQ(f)  ((uint32_t)(f) << 4)
#define R1_RECEIVE  (1u << 3)
#define R1_LOW      6u

/* GSM 850 receives with GSM 900's code and transmits with 0 (fact 6). */
static const uint8_t RX_BAND[HAL_RF_BANDS] = {1, 2, 3, 1};
static const uint8_t TX_BAND[HAL_RF_BANDS] = {1, 2, 3, 0};

uint32_t rf_bright_receive(uint8_t band, uint16_t arfcn) {
	uint32_t f = rf_downlink_units(band, arfcn);

	if (f == 0)
		return 0;
	return REG(1) | R1_BAND(RX_BAND[band]) | R1_FREQ(f) | R1_RECEIVE | R1_LOW;
}

uint32_t rf_bright_transmit(uint8_t band, uint16_t arfcn) {
	uint32_t f = rf_downlink_units(band, arfcn);

	if (f == 0)
		return 0;
	return REG(1) | R1_BAND(TX_BAND[band]) | R1_FREQ(f - rf_duplex_units(band)) | R1_LOW;
}

/* 16 bits: 0x2000 | step << 6 | the front end, range 0 -> 0x30, 1 -> 0x20, 2 -> 0x00; the
 * stock clamps the range to 2 and the step to 45 (fact 7). */
uint32_t rf_bright_gain(unsigned int range, unsigned int step) {
	static const uint8_t FRONT_END[3] = {0x30, 0x20, 0x00};

	if (range > 2)
		range = 2;
	if (step > 45)
		step = 45;
	return 0x2000u | step << 6 | FRONT_END[range];
}

/* The stock's default table (E71 A0C7C41C), words 0-18: registers in the top nibble. */
static const uint32_t BASE[] = {
        0x480000, 0x77C000, 0x000000, 0x618000, 0x502620, 0x51B400, 0x525E52, 0x537E00,
        0x547E28, 0x557E00, 0x567E00, 0x570000, 0x590000, 0, 0, 0, 0, 0, 0,
};
_Static_assert(sizeof(BASE) / sizeof(BASE[0]) == HAL_RF_INIT_TELEGRAMS, "init telegrams");

/* EELITE 27's stand-in when the block is missing (E71 A0B147B4). */
static const uint16_t DEFAULT_PAIR[2] = {0x20, 4};

unsigned int rf_bright_init_telegrams(struct hal_rf_init_telegram slots[HAL_RF_INIT_TELEGRAMS],
        unsigned int subrange, const uint16_t (*pairs)[2]) {
	for (unsigned int i = 0; i < HAL_RF_INIT_TELEGRAMS; i++) {
		uint32_t t = BASE[i];

		if (i == 1)
			t = (t & 0xF03FFFu) | (uint32_t)(subrange & 0x3Fu) << 14;
		if (i >= 7 && i <= 10) {
			/* R5 sub-register 3 takes the fourth pair, 4-6 the first three (fact 10). */
			const uint16_t *p = pairs ? pairs[(i - 7u + 3u) % HAL_RF_AM_LOOP_PAIRS] : DEFAULT_PAIR;

			t = (t & 0xFF007Fu) | (uint32_t)(p[0] & 0x3Fu) << 10 | (uint32_t)(p[1] & 7u) << 7;
		}
		/* The stock's init window waits three spacings after R6; its later windows send R0 = 0
		 * where the first sent R4 and R7 (fact 8). */
		slots[i] = (struct hal_rf_init_telegram){t, 3, i == 4 ? 3u : 0u, i < 2 ? 0u : t};
	}
	return HAL_RF_INIT_TELEGRAMS;
}
