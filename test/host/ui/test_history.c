/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include "history.h"

int main(void) {
	struct battery_log log = {0};
	struct battery_history *h = &log.data;
	uint32_t start = UINT32_MAX - 15000;
	battery_step(&log, start, BATTERY_SCREEN, 90, 3820, false);
	battery_step(&log, start + 30000, BATTERY_SCREEN, 89, 3810, false);
	assert(!h->remaining_seconds && h->drain[BATTERY_SCREEN] == 1);
	battery_step(&log, start + 120000, BATTERY_AUDIO, 88, 3800, false);
	assert(h->remaining_seconds == 5280 && h->drain[BATTERY_SCREEN] == 2);
	battery_step(&log, start + 150000, BATTERY_CALL, 88, 3800, false);
	battery_step(&log, start + 180000, BATTERY_BACKGROUND, 87, 3800, false);
	assert(h->drain[BATTERY_MIXED] == 1);
	battery_step(&log, start + 210000, BATTERY_SCREEN, 85, 3790, true);
	assert(!h->remaining_seconds && !h->drain[BATTERY_BACKGROUND]);
	battery_step(&log, start + 240000, BATTERY_CALL, 95, 3900, false);
	battery_step(&log, start + 270000, BATTERY_CALL, 94, 3880, false);
	assert(h->drain[BATTERY_CALL] == 1 && !h->remaining_seconds);
	battery_step(&log, start + 390000, BATTERY_CALL, 96, 3900, false);
	assert(!h->remaining_seconds);
	battery_step(&log, start + 420000, BATTERY_CALL, 0, 0, false);
	assert(!h->valid && !h->remaining_seconds);
	battery_step(&log, start + 450000, BATTERY_AUDIO, 70, 3700, false);
	battery_step(&log, start + 477000, BATTERY_SCREEN, 70, 3700, false);
	battery_step(&log, start + 480000, BATTERY_SCREEN, 69, 3700, false);
	assert(h->drain[BATTERY_AUDIO] == 1 && h->drain[BATTERY_CALL] == 1);
	struct battery_log graph = {0};
	h = &graph.data;
	battery_step(&graph, 0, BATTERY_SCREEN, 80, 3800, false);
	battery_step(&graph, 300000, BATTERY_SCREEN, 85, 3900, true);
	assert(h->count == 2 && h->level[0] == 80 && h->level[1] == (85 | BATTERY_EXTERNAL));
	battery_step(&graph, 900000, BATTERY_SCREEN, 85, 3900, true);
	assert(h->level[2] == BATTERY_GAP && h->level[3] == (85 | BATTERY_EXTERNAL));
	for (unsigned i = 4; i <= 300; i++)
		battery_step(&graph, i * 300000, BATTERY_SCREEN, i % 100, 3700, false);
	assert(h->count == BATTERY_POINTS && h->level[h->head] == 0);
	assert(h->level[(h->head + 1) % BATTERY_POINTS] == 12);
	return 0;
}
