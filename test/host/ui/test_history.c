/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
#include "history.h"

static void reboot(void) {
	char path[64], tmp[80];
	snprintf(path, sizeof(path), "battery-test-%ld", (long)getpid());
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	struct battery_log old = {0}, next = {0};
	battery_step(&old, 0, BATTERY_SCREEN, 90, 3900, false);
	battery_step(&old, 300000, BATTERY_SCREEN, 89, 3800, false);
	battery_step(&old, 420000, BATTERY_SCREEN, 88, 3800, false);
	old.data.idle_seconds = 230;
	old.data.active_seconds = 190;
	assert(old.data.remaining_seconds);
	assert(battery_save(&old, path, 100000) == 0);
	assert(battery_restore(&next, path, 100000, 20));
	battery_step(&next, 20, BATTERY_AUDIO, 85, 3700, false);
	assert(next.data.count == 2 && next.data.level[0] == 90 && next.data.level[1] == 85);
	assert(next.data.drain[BATTERY_SCREEN] == 2 && !next.data.remaining_seconds);
	assert(next.prior_idle == 230 && next.prior_active == 190);
	assert(rename(path, tmp) == 0);
	assert(battery_restore(&next, path, 100780, 0));
	assert(access(tmp, F_OK) != 0);
	battery_step(&next, 0, BATTERY_SCREEN, 95, 3900, true);
	assert(next.data.count == 5 && next.data.level[1] == 88);
	assert(next.data.level[2] == BATTERY_GAP && next.data.level[3] == BATTERY_GAP);
	assert(next.data.level[4] == (95 | BATTERY_EXTERNAL));
	assert(battery_restore(&next, path, 99900, 0));
	battery_step(&next, 0, BATTERY_SCREEN, 88, 3800, false);
	assert(next.data.count == 2 && next.point_ms == 120000);
	assert(battery_restore(&next, path, 186400, 0));
	battery_step(&next, 0, BATTERY_SCREEN, 50, 3700, false);
	assert(next.data.count == 1 && next.data.drain[BATTERY_SCREEN] == 2);
	FILE *f = fopen(path, "r+b");
	assert(f && fputc(0, f) != EOF && fclose(f) == 0);
	assert(!battery_restore(&next, path, 100000, 0));
	assert(remove(path) == 0);
	f = fopen(tmp, "wb");
	assert(f && fputc(1, f) != EOF && fclose(f) == 0);
	assert(!battery_restore(&next, path, 100000, 0));
	assert(access(tmp, F_OK) != 0);
}

int main(void) {
	reboot();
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
