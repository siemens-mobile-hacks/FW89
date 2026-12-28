/* SPDX-License-Identifier: MIT */
/* Host bindings for s68_radio.py. The caller keeps the blocks alive until the sweep ends. */
#include <string.h>

#include <hal/rf.h>
#include "l1_txpwr.h"

static struct l1_agc_src blocks[L1_TX_BLOCKS];
static struct l1_txpwr_cal cal;
static struct l1_agc_src rx[L1_AGC_BLOCKS];
static struct l1_agc_cal gain;

enum l1hw_rf_tx_layout l1hw_rf_tx_layout(void) {
	return L1HW_RF_TX_S68;
}

#pragma GCC visibility push(default)
void source(unsigned int id, const uint8_t *data, unsigned int size, unsigned int version) {
	for (unsigned int i = 0; i < L1_AGC_BLOCKS; i++)
		if (l1_agc_block_id[i] == id)
			rx[i] = (struct l1_agc_src){data, size, version, true};
	for (unsigned int i = 0; i < L1_TX_BLOCKS; i++)
		if (l1_tx_block_id[i] == id)
			blocks[i] = (struct l1_agc_src){data, size, version, true};
}

int parse(void) {
	unsigned int bad;

	return l1_txpwr_parse(blocks, &cal, &bad) ||
	       l1_agc_parse(rx, &gain);
}

void temperature(int dk) {
	l1_agc_temperature_dk(&gain, dk);
}

unsigned int update(int band, int state, int level, int late) {
	unsigned int i = l1_agc_position_index(band, 0);
	unsigned int power = l1_agc_power_x8(&gain, band, i, state, level);
	unsigned int next = l1_agc_next_for(&gain, band, i, state, level, late ? L1_AGC_SCAN_LATE : L1_AGC_IDLE, NULL);

	return power << 16 | next;
}

int channel(int band, int arfcn) {
	return l1_txpwr_channel(band, arfcn);
}

int telegram(int band, int arfcn) {
	return hal_rf_transmit(band, arfcn);
}

int limit(int band, int order) {
	return l1_txpwr_pcl(band, order);
}

int build(int band, int order, int state, int antenna, int index, uint8_t *out) {
	struct l1_txpwr_cond c = {0, state % 3, state / 3, antenna, index};
	struct l1_txpwr_ramp ramp;

	if (l1_txpwr_ramp(&cal, band, limit(band, order), &c, &ramp))
		return -1;
	memcpy(out, ramp.up, sizeof(ramp.up));
	memcpy(out + sizeof(ramp.up), ramp.down, sizeof(ramp.down));
	return 0;
}
#pragma GCC visibility pop
