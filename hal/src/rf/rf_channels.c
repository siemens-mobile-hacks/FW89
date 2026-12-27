/* SPDX-License-Identifier: MIT */
/*
 * The channel plan, and the channel telegrams every Hitachi transceiver takes
 * (doc/hw/gsm-l1-rf.md): to receive from the band and the ARFCN (fact 6), to transmit at the uplink
 * frequency + 80 MHz, or
 * + 82 MHz where the stock sets TX_OFFSET (fact 7; the stock's DCS 512, DCS 700 and GSM900 30
 * telegrams).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <hal/rf.h>

#include "rf_internal.h"

/* R1: bits 1:0 band (0 GSM850, 1 GSM900, 2 DCS1800, 3 PCS1900: fact 5), bits 15:2 divider, bit
 * 16 RECEIVE, bit 18 TX_OFFSET, bits 20:19 MODE. A telegram is the register's value in bits
 * 23:3 and its address in bits 2:0. */
#define R1            1u
#define R1_BAND(b)    ((uint32_t)(b) << 3)
#define R1_DIVIDER(d) ((uint32_t)(d) << 5)
#define R1_RECEIVE    (1u << 19)
#define R1_TX_OFFSET  (1u << 21)
#define R1_MODE(m)    ((uint32_t)(m) << 22)

/* The chip's band code of each band. */
static const uint8_t BAND_CODE[HAL_RF_BANDS] = {1, 2, 3, 0};

struct band_desc {
	uint16_t first, last; /* ARFCNs: one range here, E-GSM is in divider() */
	uint32_t duplex_hz;   /* downlink minus uplink */
};

static const struct band_desc BANDS[HAL_RF_BANDS] = {
        {0, 124, 45000000u},
        {512, 885, 95000000u},
        {512, 810, 80000000u},
        {128, 251, 45000000u},
};

/* The scan order of gsm-l1.md fact 13: E-GSM follows GSM900. */
static const struct {
	uint8_t band;
	uint16_t first, count;
} SCAN[] = {
        {HAL_RF_GSM900, 0, 125},
        {HAL_RF_GSM900, 975, 49},
        {HAL_RF_DCS1800, 512, 374},
        {HAL_RF_PCS1900, 512, 299},
        {HAL_RF_GSM850, 128, 124},
};

struct hal_rf_channel hal_rf_channel(unsigned int index) {
	for (size_t i = 0; i < sizeof(SCAN) / sizeof(SCAN[0]); i++) {
		if (index < SCAN[i].count)
			return (struct hal_rf_channel){SCAN[i].band, (uint16_t)(SCAN[i].first + index)};
		index -= SCAN[i].count;
	}
	return (struct hal_rf_channel){HAL_RF_BANDS, 0};
}

unsigned int hal_rf_index(uint8_t band, uint16_t arfcn) {
	unsigned int index = 0;

	if (band >= HAL_RF_BANDS)
		return HAL_RF_CHANNELS;
	for (size_t i = 0; i < sizeof(SCAN) / sizeof(SCAN[0]); i++) {
		if (SCAN[i].band == band && arfcn >= SCAN[i].first && arfcn < SCAN[i].first + SCAN[i].count)
			return index + (arfcn - SCAN[i].first);
		index += SCAN[i].count;
	}
	return HAL_RF_CHANNELS;
}

static bool low_band(uint8_t band) {
	return band == HAL_RF_GSM900 || band == HAL_RF_GSM850;
}

/*
 * The downlink in the divider's units: 200 kHz in the DCS 1800 and PCS 1900 bands and 100 kHz in
 * the low ones (fact 6). E-GSM 975-1023 lies below the GSM 900 range's end.
 */
static uint32_t divider(uint8_t band, uint16_t arfcn) {
	if (band >= HAL_RF_BANDS || hal_rf_index(band, arfcn) == HAL_RF_CHANNELS)
		return 0;
	switch (band) {
		case HAL_RF_GSM900:
			return arfcn >= 975 ? 9350u - 2u * (1024u - arfcn) : 9350u + 2u * arfcn;
		case HAL_RF_DCS1800:
			return 9026u + (arfcn - 512u);
		case HAL_RF_PCS1900:
			return 9651u + (arfcn - 512u);
		default:
			return 8692u + 2u * (arfcn - 128u);
	}
}

uint32_t rf_downlink_units(uint8_t band, uint16_t arfcn) {
	return divider(band, arfcn);
}

uint32_t rf_duplex_units(uint8_t band) {
	return band < HAL_RF_BANDS ? BANDS[band].duplex_hz / (low_band(band) ? 100000u : 200000u) : 0;
}

uint32_t hal_rf_downlink_hz(uint8_t band, uint16_t arfcn) {
	return divider(band, arfcn) * (low_band(band) ? 100000u : 200000u);
}

/* The stock sets TX_OFFSET for E-GSM 975-1023, DCS 662-885 and GSM850 205-213 (fact 6); with the
 * HD155165BP for GSM900 0-5 and 975-1023, all of DCS and PCS 552-570, 652-670 and 752-770
 * (board-s68.md fact 75; it never tunes GSM850). */
static bool tx_offset(uint8_t band, uint16_t arfcn, bool hd155165) {
	if (hd155165) {
		switch (band) {
			case HAL_RF_GSM900:
				return arfcn <= 5 || arfcn >= 975;
			case HAL_RF_DCS1800:
				return true;
			case HAL_RF_PCS1900:
				return (arfcn >= 552 && arfcn <= 570) || (arfcn >= 652 && arfcn <= 670) ||
				       (arfcn >= 752 && arfcn <= 770);
			default:
				return false;
		}
	}
	switch (band) {
		case HAL_RF_GSM900:
			return arfcn >= 975;
		case HAL_RF_DCS1800:
			return arfcn >= 662;
		case HAL_RF_GSM850:
			return arfcn >= 205 && arfcn <= 213;
		default:
			return false;
	}
}

uint32_t rf_hitachi_receive(uint8_t band, uint16_t arfcn, unsigned int mode, bool hd155165) {
	if (divider(band, arfcn) == 0)
		return 0;
	return R1 | R1_DIVIDER(divider(band, arfcn)) | R1_BAND(BAND_CODE[band]) | R1_RECEIVE |
	       (tx_offset(band, arfcn, hd155165) ? R1_TX_OFFSET : 0) | R1_MODE(mode & 3u);
}

uint32_t rf_hitachi_transmit(uint8_t band, uint16_t arfcn, bool hd155165) {
	if (divider(band, arfcn) == 0)
		return 0;
	/* The synthesiser at the uplink frequency + 80 MHz, or + 82 MHz with TX_OFFSET: the offset
	 * in the divider's units (DCS 512: 9026 - 75 = 0x22F7; DCS 700: 9214 - 65 = 0x23BD; GSM900
	 * 30: 9410 + 350 = 0x2620). */
	bool offset = tx_offset(band, arfcn, hd155165);
	uint32_t unit = low_band(band) ? 100000u : 200000u;
	uint32_t div = divider(band, arfcn) + (offset ? 82000000u : 80000000u) / unit -
	               BANDS[band].duplex_hz / unit;

	return R1 | R1_DIVIDER(div) | R1_BAND(BAND_CODE[band]) | (offset ? R1_TX_OFFSET : 0);
}
