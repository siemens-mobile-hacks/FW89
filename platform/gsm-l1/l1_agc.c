/* SPDX-License-Identifier: MIT */
/*
 * The receive gains of layer 1 (l1_agc.h): every channel has a gain state, the stock's start-up
 * one at first, moved by each of its measurements as the stock moves it, and the windows that
 * receive or measure it take that state. The calibration comes from the phone's own EELITE.
 * The S68 keeps its fixed gains: its HD155165BP takes the front-end bits as stage switches
 * (board-s68.md facts 73, 76), so the stock's ranges don't map onto it.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/os.h>

#include "../power/eelite.h"
#include "l1_agc.h"
#include "l1_internal.h"

static struct l1_agc_cal cal;
static uint16_t gain[HAL_RF_CHANNELS];
static int load_result = 1; /* 1: not loaded yet */

#ifdef FW89_BOARD_S68
#define AGC_ON 0
#else
#define AGC_ON 1
#endif

#define FIND_MAX 8u
static uint8_t inline_copy[FIND_MAX][EELITE_INLINE_MAX]; /* small blocks the index holds itself */

static void find_blocks(const uint16_t *ids, unsigned int n, struct l1_agc_src *src) {
	memset(src, 0, sizeof(*src) * n);
	for (size_t i = 0; i < FW89_FLASH_REGION_COUNT; i++) {
		const struct fw89_board_region *r = &fw89_board_regions[i];

		if (strcmp(r->name, "EELITE") != 0)
			continue;
		for (unsigned int b = 0; b < n; b++) {
			struct eelite_block e;

			if (b >= FIND_MAX ||
			    eelite_find((const uint8_t *)(uintptr_t)r->start, r->size, ids[b], &e) != 0)
				continue;
			const uint8_t *data = e.data;

			if (data == e.inline_data) {
				memcpy(inline_copy[b], e.inline_data, sizeof(inline_copy[b]));
				data = inline_copy[b];
			}
			src[b] = (struct l1_agc_src){data, e.size, e.version, true};
		}
		return;
	}
}

void l1_agc_load(void) {
	struct l1_agc_src src[L1_AGC_BLOCKS];

	for (unsigned int i = 0; i < HAL_RF_CHANNELS; i++)
		gain[i] = HAL_RF_GAIN_INITIAL;
	if (!AGC_ON || load_result != 1)
		return;
	find_blocks(l1_agc_block_id, L1_AGC_BLOCKS, src);
	load_result = l1_agc_parse(src, &cal);
}

int l1_tx_check(unsigned int *bad_block_id) {
	struct l1_agc_src src[L1_TX_BLOCKS];
	unsigned int bad = 0;
	int ret;

	find_blocks(l1_tx_block_id, L1_TX_BLOCKS, src);
	ret = l1_tx_cal_check(src, &bad);
	*bad_block_id = ret < 0 ? l1_tx_block_id[bad] : 0;
	return ret;
}

int l1_agc_status(unsigned int *bad_block_id) {
	if (bad_block_id)
		*bad_block_id = load_result < 0 ? l1_agc_block_id[cal.bad_block] : 0;
	return load_result;
}

static unsigned int index_of(struct gsm_l1_channel c) {
	return hal_rf_index(c.band, c.arfcn);
}

uint16_t l1_agc_gain(struct gsm_l1_channel c) {
	unsigned int i = index_of(c);

	return AGC_ON && i < HAL_RF_CHANNELS ? gain[i] : HAL_RF_GAIN_INITIAL;
}

uint8_t l1_agc_measured(struct gsm_l1_channel c, uint16_t used, int16_t level) {
	unsigned int i = index_of(c);

	if (!AGC_ON || i >= HAL_RF_CHANNELS || load_result == 1)
		return l1_rxlev_of(level);
	gain[i] = l1_agc_next(&cal, c.band, i, used, level);
	return l1_agc_rxlev(l1_agc_power_x8(&cal, c.band, i, used, level));
}

bool l1_agc_on(void) {
	return AGC_ON;
}
