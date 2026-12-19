/* SPDX-License-Identifier: MIT */
/*
 * hal/rf: the scan order and the channel, gain and init telegrams against the stock's
 * (doc/hw/gsm-l1-rf.md facts 6-8, 11; the stock's transmit telegrams of fact 7). On the S68 the
 * stock S68's telegrams instead (doc/hw/board-s68.md facts 74-77).
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/rf.h>

#include "tap.h"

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

#if FW89_IMAGE_HAS_S68
	/* The stock S68's telegrams (register value << 3 | address): its first scan telegram, a
	 * channel without TX_OFFSET, a PCS one with it, the cell and its uplink (facts 75, 77). */
	tap_eq_u32("GSM900 ARFCN 1 receive R1 = 0x059221 (TX_OFFSET)", 0x059221u << 3 | 1u, hal_rf_receive(HAL_RF_GSM900, 1, HAL_RF_MODE_RX));
	tap_eq_u32("GSM900 ARFCN 6 receive R1 = 0x019249", 0x019249u << 3 | 1u, hal_rf_receive(HAL_RF_GSM900, 6, HAL_RF_MODE_RX));
	tap_eq_u32("PCS1900 ARFCN 552 receive R1 = 0x05976F", 0x05976Fu << 3 | 1u, hal_rf_receive(HAL_RF_PCS1900, 552, HAL_RF_MODE_RX));
	tap_eq_u32("DCS1800 ARFCN 512 receive R1 = 0x058D0A", 0x058D0Au << 3 | 1u, hal_rf_receive(HAL_RF_DCS1800, 512, HAL_RF_MODE_RX));
	tap_eq_u32("DCS1800 ARFCN 512 transmit R1 = 0x048C06", 0x048C06u << 3 | 1u, hal_rf_transmit(HAL_RF_DCS1800, 512));
	tap_eq_u32("transmit R3 = 0x00, one byte", 3u, hal_rf_transmit_aux());
	tap_eq_u32("transmit R3 bytes", 1u, hal_rf_transmit_aux_bytes());
	/* The stock S68's start-up gain: R2 0x16 (fact 76). */
	tap_eq_u32("R2 of the start-up gain = 0x0016", 0x16u << 3 | 2u, hal_rf_gain(HAL_RF_GAIN_INITIAL));

	const uint32_t stock[] = {0x01u << 3 | 4u, 0x000000u << 3 | 5u, 0x000A01u << 3 | 5u,
	        0x000000u << 3 | 6u, 0x1F8989u << 3 | 6u, 0x00221Au << 3 | 6u, 0x000003u << 3 | 6u,
	        0x000021u << 3 | 0u};
	const unsigned int bytes[] = {1, 3, 3, 3, 3, 3, 3, 3};
	const char *init_name = "RF init telegrams are the stock S68's eight (board-s68.md fact 74)";
#else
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

	const uint32_t stock[] = {0x000001, 0x000045, 0x130306, 0x008A8E, 0x079296, 0x700026, 0x000007};
	const unsigned int bytes[] = {3, 3, 3, 3, 3, 3, 1};
	const char *init_name = "RF init telegrams are the stock's slots 0-6 and 9 (fact 8)";
#endif
	struct hal_rf_init_telegram init[HAL_RF_INIT_TELEGRAMS];
	unsigned int n = hal_rf_init_telegrams(init);
	bool same = n == sizeof(stock) / sizeof(stock[0]);

	for (unsigned int i = 0; same && i < n; i++)
		same = init[i].telegram == stock[i] && init[i].bytes == bytes[i];
	tap_ok(same, "%s", init_name);
#if !FW89_IMAGE_HAS_S68
	/* With the AM loop's pairs, R6 sub-registers 4-7 as the stock's (gsm-l1-rf.md fact 25):
	 * sub-register 4 the fourth pair, 5-7 the first three. Made-up pairs, not a phone's. */
	static const uint16_t pairs[HAL_RF_AM_LOOP_PAIRS][2] = {{0x21, 1}, {0x02, 2}, {0x3F, 7}, {0x10, 4}};
	const uint32_t am[] = {0x0E0004u | 0x10u << 8 | 4u << 14, 0x0E0005u | 0x21u << 8 | 1u << 14,
	                       0x0E0006u | 0x02u << 8 | 2u << 14, 0x0E0007u | 0x3Fu << 8 | 7u << 14};

	hal_rf_am_loop(pairs);
	n = hal_rf_init_telegrams(init);
	same = n == 10 && init[9].telegram == 7u && init[9].bytes == 1;
	for (unsigned int i = 0; same && i < 4; i++)
		same = init[5 + i].telegram == (am[i] << 3 | 6u) && init[5 + i].bytes == 3;
	tap_ok(same, "RF init telegrams with the AM loop's pairs: ten, R6 4-7 carry them");
	hal_rf_am_loop(NULL);
#endif
	tap_eq_u32("the HD155153NP's end telegram R4 = 0", 0x04u, hal_rf_end());

	/* The Bright 6PLA (gsm-l1-rf-bright6pla.md facts 6-11): the stock E71's traced telegrams and
	 * its table's rule, on any board. */
	enum hal_rf_chip was = hal_rf_chip();

	hal_rf_select(HAL_RF_BRIGHT6PLA, 31);
	tap_eq_u32("Bright: GSM900 ARFCN 1 receive", 0x16488Eu, hal_rf_receive(HAL_RF_GSM900, 1, HAL_RF_MODE_RX));
	tap_eq_u32("Bright: DCS1800 ARFCN 512 receive, monitor alike", 0x1A342Eu, hal_rf_receive(HAL_RF_DCS1800, 512, HAL_RF_MODE_MONITOR));
	tap_eq_u32("Bright: DCS1800 ARFCN 512 transmit at the uplink", 0x1A1676u, hal_rf_transmit(HAL_RF_DCS1800, 512));
	tap_eq_u32("Bright: E-GSM ARFCN 975 transmit", 0x162626u, hal_rf_transmit(HAL_RF_GSM900, 975));
	tap_eq_u32("Bright: PCS1900 ARFCN 512 receive", 0x1E5B3Eu, hal_rf_receive(HAL_RF_PCS1900, 512, HAL_RF_MODE_RX));
	tap_eq_u32("Bright: GSM850 ARFCN 128 receives with band code 1", 0x161F4Eu, hal_rf_receive(HAL_RF_GSM850, 128, HAL_RF_MODE_RX));
	tap_eq_u32("Bright: GSM850 ARFCN 128 transmits with band code 0", 0x120326u, hal_rf_transmit(HAL_RF_GSM850, 128));
	tap_eq_u32("Bright: an invalid channel has no telegram", 0, hal_rf_receive(HAL_RF_GSM900, 125, HAL_RF_MODE_RX));
	tap_eq_u32("Bright: the start-up gain 0x23E0", 0x23E0u, hal_rf_gain(HAL_RF_GAIN_INITIAL));
	tap_eq_u32("Bright: range 0, step 0", 0x2030u, hal_rf_gain(HAL_RF_GAIN(0, 0)));
	tap_eq_u32("Bright: range 3 and step 63 clamp to 2 and 45", 0x2B40u, hal_rf_gain(HAL_RF_GAIN(3, 63)));
	tap_eq_u32("Bright: the HD R2 0x2D is range 2, step 45", 0x2B40u, hal_rf_gain_r2(0x2D));
	tap_eq_u32("Bright: transmit R3 0x302804", 0x302804u, hal_rf_transmit_aux());
	tap_eq_u32("Bright: transmit R3 bytes", 3u, hal_rf_transmit_aux_bytes());
	tap_eq_u32("Bright: end R4 = 0", 0x40u, hal_rf_end());
	tap_eq_u32("Bright: the emulator cell's level at the start-up gain", 103u, (uint32_t)hal_rf_level_ref());
	tap_eq_u32("Bright: transmit end R6 = 0", 0x60u, hal_rf_transmit_end());

	n = hal_rf_init_telegrams(init);
	same = n == 19 && init[0].telegram == 0x480000u && init[1].telegram == 0x77C000u &&
	       init[3].telegram == 0x618000u && init[4].gap == 3 && init[7].telegram == 0x538200u &&
	       init[12].telegram == 0x590000u && init[18].telegram == 0;
	for (unsigned int i = 0; i < n; i++)
		same = same && init[i].bytes == 3 && (i == 4 || init[i].gap == 0) &&
		       init[i].again == (i < 2 ? 0 : init[i].telegram);
	tap_ok(same, "Bright: nineteen init telegrams, the stock's defaults, a pause before the fifth, R0 for R4 and R7 later");
	{
		/* Made-up pairs, not a phone's: sub-register 3 the fourth, 4-6 the first three. */
		static const uint16_t pairs[HAL_RF_AM_LOOP_PAIRS][2] = {{0x21, 1}, {0x02, 2}, {0x3F, 7}, {0x10, 4}};

		hal_rf_am_loop(pairs);
		hal_rf_select(HAL_RF_BRIGHT6PLA, 5);
		n = hal_rf_init_telegrams(init);
		same = init[1].telegram == (0x700000u | 5u << 14) &&
		       init[7].telegram == (0x530000u | 0x10u << 10 | 4u << 7) &&
		       init[8].telegram == (0x540028u | 0x21u << 10 | 1u << 7) &&
		       init[9].telegram == (0x550000u | 0x02u << 10 | 2u << 7) &&
		       init[10].telegram == (0x560000u | 0x3Fu << 10 | 7u << 7);
		tap_ok(same, "Bright: R7 carries the sub-range, R5 3-6 the AM loop's pairs");
		hal_rf_am_loop(NULL);
	}
	hal_rf_select(was, 0);
	(void)memset;
}
