/* SPDX-License-Identifier: MIT */
/*
 * hal/rf: the scan order and the channel, gain and init telegrams against the stock's
 * (doc/hw/gsm-l1-rf.md facts 6-8, 11; the stock's transmit telegrams of fact 7).
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <hal/rf.h>

#include "../tap.h"

static bool check(unsigned int index, uint8_t band, uint16_t arfcn) {
	struct hal_rf_channel c = hal_rf_channel(index);

	return c.band == band && c.arfcn == arfcn && hal_rf_index(band, arfcn) == index;
}

HALTEST_SUITE(rf) {
	/* The stock's scan order: GSM900, E-GSM, DCS1800, PCS1900, GSM850 (gsm-l1.md fact 13). */
	bool order = check(0, HAL_RF_GSM900, 0) && check(124, HAL_RF_GSM900, 124) &&
	        check(125, HAL_RF_GSM900, 975) && check(173, HAL_RF_GSM900, 1023) &&
	        check(174, HAL_RF_DCS1800, 512) && check(547, HAL_RF_DCS1800, 885) &&
	        check(548, HAL_RF_PCS1900, 512) && check(846, HAL_RF_PCS1900, 810) &&
	        check(847, HAL_RF_GSM850, 128) && check(970, HAL_RF_GSM850, 251) &&
	        hal_rf_channel(HAL_RF_CHANNELS).band == HAL_RF_BANDS &&
	        hal_rf_index(HAL_RF_BANDS, 1) == HAL_RF_CHANNELS &&
	        hal_rf_index(HAL_RF_DCS1800, 128) == HAL_RF_CHANNELS;

	tap_ok(order, "971 channels in the stock's scan order, band and ARFCN back to the index");
	tap_eq_u32("DCS 1800 ARFCN 512 downlink 1805.2 MHz", 1805200000u, hal_rf_downlink_hz(HAL_RF_DCS1800, 512));
	tap_eq_u32("E-GSM ARFCN 1023 downlink 934.8 MHz", 934800000u, hal_rf_downlink_hz(HAL_RF_GSM900, 1023));
	tap_eq_u32("E-GSM ARFCN 975 downlink 925.2 MHz", 925200000u, hal_rf_downlink_hz(HAL_RF_GSM900, 975));
	tap_eq_u32("GSM 850 ARFCN 251 downlink 893.8 MHz", 893800000u, hal_rf_downlink_hz(HAL_RF_GSM850, 251));

	/* Receive telegrams: the stock's first scan telegram (fact 6) and its serving-cell ones. */
	tap_eq_u32("GSM900 ARFCN 1 receive R1 = 0x019221", 0x00C9109u, hal_rf_receive(HAL_RF_GSM900, 1, HAL_RF_MODE_RX));
	tap_eq_u32("GSM900 ARFCN 30 receive R1 = 0x019309", 0x00C9849u, hal_rf_receive(HAL_RF_GSM900, 30, HAL_RF_MODE_RX));
	tap_eq_u32("DCS1800 ARFCN 512 receive R1 = 0x018D0A", 0x00C6851u, hal_rf_receive(HAL_RF_DCS1800, 512, HAL_RF_MODE_RX));
	tap_eq_u32("DCS1800 ARFCN 512 monitor R1 = 0x198D0A (MODE 3)", 0x00CC6851u, hal_rf_receive(HAL_RF_DCS1800, 512, HAL_RF_MODE_MONITOR));
	tap_eq_u32("DCS1800 ARFCN 700 receive R1 = 0x058FFA (TX_OFFSET)", 0x02C7FD1u, hal_rf_receive(HAL_RF_DCS1800, 700, HAL_RF_MODE_RX));
	tap_eq_u32("E-GSM ARFCN 975 receive R1 has TX_OFFSET", 0x02C8489u, hal_rf_receive(HAL_RF_GSM900, 975, HAL_RF_MODE_RX));
	tap_eq_u32("PCS1900 ARFCN 512 receive R1", 0x0CB679u, hal_rf_receive(HAL_RF_PCS1900, 512, HAL_RF_MODE_RX));
	tap_eq_u32("GSM850 ARFCN 128 receive R1", 0x0C3E81u, hal_rf_receive(HAL_RF_GSM850, 128, HAL_RF_MODE_RX));
	tap_eq_u32("an invalid channel has no telegram", 0, hal_rf_receive(HAL_RF_GSM900, 125, HAL_RF_MODE_RX));

	/* Transmit telegrams, the stock's three (fact 7). */
	tap_eq_u32("DCS1800 ARFCN 512 transmit R1 = 0x008BDE", 0x0045EF1u, hal_rf_transmit(HAL_RF_DCS1800, 512));
	tap_eq_u32("DCS1800 ARFCN 700 transmit R1 = 0x048EF6", 0x02477B1u, hal_rf_transmit(HAL_RF_DCS1800, 700));
	tap_eq_u32("GSM900 ARFCN 30 transmit R1 = 0x09881", 0x004C409u, hal_rf_transmit(HAL_RF_GSM900, 30));
	tap_eq_u32("an invalid channel has no transmit telegram", 0, hal_rf_transmit(HAL_RF_PCS1900, 811));

	/* Gain: the stock's start-up gain 0x004F (range 1, step 15) and the three front-end ranges. */
	tap_eq_u32("R2 of the start-up gain 0x004F = 0x0000047A", 0x0000047Au, hal_rf_gain(HAL_RF_GAIN_INITIAL));
	tap_eq_u32("R2 of range 0, step 0", (0xC0u << 3) | 2u, hal_rf_gain(HAL_RF_GAIN(0, 0)));
	tap_eq_u32("R2 of range 2, step 45", (45u << 3) | 2u, hal_rf_gain(HAL_RF_GAIN(2, 45)));

	struct hal_rf_init_telegram init[HAL_RF_INIT_TELEGRAMS];
	hal_rf_init_telegrams(init);
	const uint32_t stock[] = {0x000001, 0x000045, 0x130306, 0x008A8E, 0x079296, 0x700026, 0x000007};
	const unsigned int bytes[] = {3, 3, 3, 3, 3, 3, 1};
	bool same = true;

	for (unsigned int i = 0; i < HAL_RF_INIT_TELEGRAMS; i++)
		same = same && init[i].telegram == stock[i] && init[i].bytes == bytes[i];
	tap_ok(same, "RF init telegrams are the stock's slots 0-6 and 9 (fact 8)");
	(void)memset;
}
