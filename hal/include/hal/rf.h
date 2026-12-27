/* SPDX-License-Identifier: MIT */
/*
 * The RF transceiver: the HD155153NP (doc/hw/gsm-l1-rf.md), the S68's HD155165BP with the stock
 * S68's values where they differ (doc/hw/board-s68.md facts 73-77), or the E71's Bright 6PLA
 * (doc/hw/gsm-l1-rf-bright6pla.md); on the SGOLD the HD155155, HD155165BP or PMB6270. None has
 * registers on the ARM bus: the TPU strobes 24-bit telegrams to it (hal/tpu.h). The receive channel
 * telegram is computed from the band and the ARFCN, as from the stock's table (fact 6); the
 * transmit one from the receive one (fact 7). The telegrams below are the HD155153NP's until
 * hal_rf_select() picks the Bright 6PLA. One user: platform/gsm-l1 (and the HAL tests).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * The chip the telegrams are for. The stock can't tell them apart (each stock build links one
 * driver, gsm-l1-rf-bright6pla.md fact 1) and the RF SSC can't be read, so the caller decides
 * from the phone's calibration (fact 23, D130). subrange: the Bright's AFC sub-range for R7
 * (0-63, fact 9); ignored for the HD155153NP. Before the first hal_rf_init_telegrams().
 */
enum hal_rf_chip {
	HAL_RF_HD155153NP, /* the HD155165BP on the S68 */
	HAL_RF_BRIGHT6PLA,
	/* The SGOLD's (rf_sgold.c, doc/hw/gsm-l1-sgold.md), picked by a strap and the board. */
	HAL_RF_HD155155,
	HAL_RF_HD155165,
	HAL_RF_PMB6270,
};
void hal_rf_select(enum hal_rf_chip chip, unsigned int subrange);
enum hal_rf_chip hal_rf_chip(void);
/* SGOLD: selects the chip the strap HW_DET_RF_TYPE and the board name, as the stocks do. Before
 * hal_rf_board_init(). */
void hal_rf_detect(void);
/* SGOLD: the pin by which the stock picks the transmit power's channel correction. */
bool hal_rf_antenna(void);

/* GSM900 0-124, E-GSM 975-1023, DCS1800 512-885, PCS1900 512-810 and GSM850 128-251, in this
 * order: the stock's scan order (gsm-l1.md fact 13). */
#define HAL_RF_CHANNELS 971u

enum hal_rf_band {
	HAL_RF_GSM900,
	HAL_RF_DCS1800,
	HAL_RF_PCS1900,
	HAL_RF_GSM850,
	HAL_RF_BANDS
};

/* A channel by scan index, 0..HAL_RF_CHANNELS-1. */
struct hal_rf_channel {
	uint8_t band;
	uint16_t arfcn;
};
struct hal_rf_channel hal_rf_channel(unsigned int index);
/* The scan index of a channel; HAL_RF_CHANNELS if the band or the ARFCN is not one of the four
 * bands' (the same numbers name a DCS1800 and a PCS1900 channel, so the band is needed). */
unsigned int hal_rf_index(uint8_t band, uint16_t arfcn);

/* Downlink frequency in Hz. */
uint32_t hal_rf_downlink_hz(uint8_t band, uint16_t arfcn);

/* R1's MODE field (bits 20:19): the stock's receive windows use 0 and its monitors 3. */
#define HAL_RF_MODE_RX 0u
#define HAL_RF_MODE_MONITOR 3u

/* Telegrams, as hal_tpu_slot() takes them: on the HD155153NP value << 3 | register address, on
 * the Bright register << 20 | value. */
/* R1 for receiving a channel: band, divider, RECEIVE and the stock's TX_OFFSET ranges (fact 6). */
uint32_t hal_rf_receive(uint8_t band, uint16_t arfcn, unsigned int mode);
/*
 * R1 for transmitting on it: RECEIVE clear and the synthesiser at the uplink frequency + 80 MHz,
 * or + 82 MHz where the receive telegram sets TX_OFFSET (facts 6, 7: DCS 512 = 0x008BDE, DCS 700
 * = 0x048EF6, GSM900 30 = 0x09881).
 */
uint32_t hal_rf_transmit(uint8_t band, uint16_t arfcn);

/* SGOLD: the telegram after the channel's, to receive or to transmit: the PMB6270's second part,
 * the HD155155's 000602 to receive; 0: none. */
uint32_t hal_rf_second(uint8_t band, uint16_t arfcn, bool transmit);

/* R3 as the stock sends it 170 us after the transmit R1 (T-EL71-IDLE 8.0924 s, 8.4109 s): the
 * register's meaning is unknown, the value is 0x3F81 on every transmit seen; the S68 sends 0x00
 * (one byte). The byte count is hal_rf_transmit_aux_bytes(). */
uint32_t hal_rf_transmit_aux(void);
unsigned int hal_rf_transmit_aux_bytes(void);
/* The Bright's R3 is 0x302804 (gsm-l1-rf-bright6pla.md fact 11). */

/* R4 = 0, one byte: what ends every receive and transmit window (0x04; the Bright's 0x40). */
uint32_t hal_rf_end(void);
unsigned int hal_rf_end_bytes(void); /* the PMB6270's has three */
/* The telegram before it at the end of a transmit on the Bright, R6 = 0 (0x60, one byte, fact
 * 12); the HD155153NP has none and gets hal_rf_end(). */
uint32_t hal_rf_transmit_end(void);

/*
 * Gain state (fact 11): bits 15:8 a signed residual (dB x 8), bits 7:6 the front-end range, bits
 * 5:0 the PGA step. HAL_RF_GAIN_INITIAL is the stock's start-up gain: range 1, step 15; on the
 * S68 range 2, step 22 (R2 0x16, board-s68.md fact 76).
 */
#define HAL_RF_GAIN(range, step) ((uint16_t)(((range) << 6) | (step)))
uint16_t hal_rf_gain_initial(void);
#define HAL_RF_GAIN_INITIAL hal_rf_gain_initial()
/* The monitor level (quarter dB) of the emulator's cell, -60 dBm, at HAL_RF_GAIN_INITIAL: 48 on
 * the EL71 and S75, 207 on the S68 (gsm-l1-rf.md fact 14; board-s68.md fact 76), 103 with the
 * Bright 6PLA (gsm-l1-rf-bright6pla.md fact 22). Provisional until the calibration blocks are
 * read. */
int16_t hal_rf_level_ref(void);
/* Whose uplink window the phone's stock uses (doc/hw/gsm-l1.md fact 28): the EL71's (also the
 * S68's), the S75's, or the E71's (the Bright 6PLA). */
enum hal_rf_tx_layout {
	HAL_RF_TX_EL71,
	HAL_RF_TX_S75,
	HAL_RF_TX_E71,
	HAL_RF_TX_S68, /* EL71 events, S68 MODU_INIT */
};
enum hal_rf_tx_layout hal_rf_tx_layout(void);
#define HAL_RF_GAIN_RANGE(g) (((g) >> 6) & 3u)
#define HAL_RF_GAIN_STEP(g)  ((g) & 0x3Fu)
/* R2: FRONT_END from the range (0 -> 3, 1 -> 2, 2 -> 0) and the PGA step; on the Bright
 * 0x2000 | step << 6 | 0x30, 0x20 or 0x00 (two bytes either way). */
uint32_t hal_rf_gain(uint16_t gain);
/* SGOLD: its state is bit 7 the amplifier, bit 6 the PMB6270's other 6 dB, bits 5:0 the step; the
 * Hitachi chips' depends on the band. */
uint32_t hal_rf_gain_in(uint8_t band, uint16_t gain);
unsigned int hal_rf_gain_bytes(void);
/* The gain telegram of a raw HD155153NP R2 value: bits 5:0 PGA step, bits 7:6 front end (fact
 * 5); on the Bright the gain state of the same front end (3 -> range 0, 2 -> 1, 0 and 1 -> 2). */
uint32_t hal_rf_gain_r2(uint8_t r2);

/* The RF init telegrams of gsm-l1-rf.md fact 8: R1 = 0, R5 = 0x000008, R6 sub-registers 0, 1, 2,
 * then 4-7 with the AM loop's calibration (hal_rf_am_loop()), then R7 = 0 (one byte): ten, the
 * stock's. Without the calibration R6 sub-register 4 goes without it and 5-7 not at all: seven. The
 * S68's are eight (board-s68.md fact 74). The Bright's are nineteen, the AM loop's pairs in R5
 * sub-registers 3-6 and the sub-range in R7 (gsm-l1-rf-bright6pla.md facts 8-10).
 * HAL_RF_INIT_TELEGRAMS is the most there are. gap: spacings the stock's init window waits
 * before sending the telegram (three before the Bright's fifth, otherwise 0); again: what the
 * stock sends in its place in the init windows after the radio's first (the Bright's R4 and R7
 * become R0 = 0, gsm-l1-rf-bright6pla.md fact 8; otherwise the telegram itself). */
#define HAL_RF_INIT_TELEGRAMS 19u
struct hal_rf_init_telegram {
	uint32_t telegram;
	unsigned int bytes;
	unsigned int gap;
	uint32_t again;
};
/* The AM loop's four (a, b) pairs of EELITE 27 (gsm-l1-rf.md fact 25), or NULL: none. R6
 * sub-registers 5, 6, 7 and 4 carry pairs 0-3 in telegram bits 16:11 (a) and 19:17 (b); on the
 * Bright R5 sub-registers 4, 5, 6 and 3 in value bits 15:10 and 9:7, the stock's (0x20, 4) for a
 * missing block. Not on the S68. */
#define HAL_RF_AM_LOOP_PAIRS 4u
void hal_rf_am_loop(const uint16_t pairs[HAL_RF_AM_LOOP_PAIRS][2]);
/* Fills slots[0..n) in the stock's order and returns n. */
unsigned int hal_rf_init_telegrams(struct hal_rf_init_telegram slots[HAL_RF_INIT_TELEGRAMS]);

/*
 * The radio's pins and rails (facts 1-3): T_OUT2, T_OUT3, T_OUT8 and RF_STR0 to the TPU, PM_RF2_EN
 * high, then the stock's supply writes RF_VOLTAGE 0x12, RF_ENABLE 0x01, RF_VOLTAGE 0x1A,
 * RF_ENABLE 0x03 (VRF1, then VRF2, at 2.85 V; VRF3's level 1 as the stock sets it). Returns 0 or a
 * negative errno. hal_rf_board_stop() drives PM_RF2_EN low; the E71 stock's Bright driver leaves
 * it high (gsm-l1-rf-bright6pla.md fact 13), and so does it with the Bright selected.
 */
int hal_rf_board_init(void);
void hal_rf_board_stop(void);
/* PM_RF2_EN between two paging blocks, from an interrupt: the EL71, the S75 (gsm-l1-rf.md fact 56) and
 * the SGOLD phones with the PMB6270 (gsm-l1-sgold.md "Supplies"), as their stocks. False on the others,
 * where the pin stays as it is. */
bool hal_rf_board_power(bool on);
