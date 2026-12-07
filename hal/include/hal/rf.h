/* SPDX-License-Identifier: MIT */
/*
 * The HD155153NP transceiver (doc/hw/gsm-l1-rf.md). It has no registers on the ARM bus: the TPU
 * strobes 24-bit telegrams to it (hal/tpu.h). The receive channel telegram is computed from the
 * band and the ARFCN, as from the stock's table (fact 6); the transmit one from the receive one
 * (fact 7). One user: platform/gsm-l1 (and the HAL tests).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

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

/* Telegrams, as hal_tpu_slot() takes them: value << 3 | register address. */
/* R1 for receiving a channel: band, divider, RECEIVE and the stock's TX_OFFSET ranges (fact 6). */
uint32_t hal_rf_receive(uint8_t band, uint16_t arfcn, unsigned int mode);
/*
 * R1 for transmitting on it: RECEIVE clear and the synthesiser at the uplink frequency + 80 MHz,
 * or + 82 MHz where the receive telegram sets TX_OFFSET (facts 6, 7: DCS 512 = 0x008BDE, DCS 700
 * = 0x048EF6, GSM900 30 = 0x09881).
 */
uint32_t hal_rf_transmit(uint8_t band, uint16_t arfcn);

/* R3 as the stock sends it 170 us after the transmit R1 (T-EL71-IDLE 8.0924 s, 8.4109 s): the
 * register's meaning is unknown, the value is 0x3F81 on every transmit seen. */
uint32_t hal_rf_transmit_aux(void);

/*
 * Gain state (fact 11): bits 15:8 a signed residual (dB x 8), bits 7:6 the front-end range, bits
 * 5:0 the PGA step. HAL_RF_GAIN_INITIAL is the stock's start-up gain: range 1, step 15.
 */
#define HAL_RF_GAIN(range, step) ((uint16_t)(((range) << 6) | (step)))
#define HAL_RF_GAIN_INITIAL HAL_RF_GAIN(1, 15)
#define HAL_RF_GAIN_RANGE(g) (((g) >> 6) & 3u)
#define HAL_RF_GAIN_STEP(g)  ((g) & 0x3Fu)
/* R2: FRONT_END from the range (0 -> 3, 1 -> 2, 2 -> 0) and the PGA step. */
uint32_t hal_rf_gain(uint16_t gain);
/* The gain telegram of a raw R2 value: bits 5:0 PGA step, bits 7:6 front end (fact 5). */
uint32_t hal_rf_gain_r2(uint8_t r2);

/* The RF init telegrams of gsm-l1-rf.md fact 8, less R6 sub-registers 5-7, which are per phone:
 * R1 = 0, R5 = 0x000008, R6 sub-registers 0, 1, 2 and 4, then R7 = 0 (one byte). */
#define HAL_RF_INIT_TELEGRAMS 7u
struct hal_rf_init_telegram {
	uint32_t telegram;
	unsigned int bytes;
};
/* Fills slots[0..HAL_RF_INIT_TELEGRAMS) in the stock's order. */
void hal_rf_init_telegrams(struct hal_rf_init_telegram slots[HAL_RF_INIT_TELEGRAMS]);

/*
 * The radio's pins and rails (facts 1-3): T_OUT2, T_OUT3, T_OUT8 and RF_STR0 to the TPU, PM_RF2_EN
 * high, then VRF1 and VRF2 at 2.85 V keeping VRF3's level. Returns 0 or a negative errno; a
 * RAM-boot image has no radio: -ENOTSUP.
 */
int hal_rf_board_init(void);
