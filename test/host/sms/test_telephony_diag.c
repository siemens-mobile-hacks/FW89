/* SPDX-License-Identifier: MIT */
/* services/telephony's self-logging rules (diag.c): the rate limit and the events from polls. */
#include <assert.h>
#include <string.h>

#include "diag.h"

#define MIN (60u * 1000u)

static void check_limit(void) {
	struct diag_limit l = {0};
	uint32_t held = 99;

	/* The first one, whenever it comes. */
	assert(diag_limit_take(&l, 5 * MIN, &held) && held == 0);
	/* Then one per ten minutes: those in between are counted. */
	for (unsigned i = 1; i < 40; i++)
		assert(!diag_limit_take(&l, 5 * MIN + i * 15000u, &held));
	assert(!diag_limit_take(&l, 15 * MIN - 1, &held));
	assert(diag_limit_take(&l, 15 * MIN, &held) && held == 40);
	/* A quiet hour: the next is logged with nothing held back. */
	assert(diag_limit_take(&l, 75 * MIN, &held) && held == 0);
	assert(!diag_limit_take(&l, 76 * MIN, &held));
	assert(diag_limit_take(&l, 90 * MIN, &held) && held == 1);

	/* Kinds are limited each on its own. */
	struct diag_limit a = {0}, b = {0};
	assert(diag_limit_take(&a, 0, &held));
	assert(diag_limit_take(&b, 1, &held));
	assert(!diag_limit_take(&a, 2, &held) && !diag_limit_take(&b, 3, &held));
	/* Ten hours of failures every 22 s (the EL71 log's pace): 59 logged (616 s apart), not 1637. */
	struct diag_limit lu = {0};
	unsigned logged = 0, total = 0;
	for (uint64_t t = 0; t < 600u * MIN; t += 22000u, total++)
		logged += diag_limit_take(&lu, t, &held);
	assert(logged == 59 && total == 1637);
}

static struct l23_state camped(void) {
	struct l23_state s;
	memset(&s, 0, sizeof(s));
	s.arfcn = 42;
	s.rxlev_dbm = -63;
	return s;
}

static void check_edges(void) {
	struct diag_seen seen = {0};
	struct l23_state s = camped();

	/* The first poll sets the scene: no events, even for a state that would give one. */
	s.lu_waiting = true;
	assert(diag_edges(&seen, &s) == 0);
	assert(diag_edges(&seen, &s) == 0);
	/* A location update fails: T3211 starts; it runs out and the next attempt fails again. */
	s.lu_waiting = false;
	assert(diag_edges(&seen, &s) == 0);
	s.lu_waiting = true;
	assert(diag_edges(&seen, &s) == 1u << DIAG_LU_FAILED);
	/* Rejected: limited service. */
	s.lu_waiting = false;
	s.limited = true;
	s.lu_cause = 13;
	assert(diag_edges(&seen, &s) == 1u << DIAG_LU_REJECTED);
	/* Two attaches fail between polls: one event (the count says how many in the line). */
	s.attach_failures = 2;
	assert(diag_edges(&seen, &s) == 1u << DIAG_ATTACH_FAILED);
	assert(diag_edges(&seen, &s) == 0);
	/* The camp is lost, the search finds nothing. */
	s = camped();
	s.attach_failures = 2;
	s.searching = true;
	s.arfcn = -1;
	assert(diag_edges(&seen, &s) == 1u << DIAG_COVERAGE_LOST);
	s.searching = false;
	s.no_cell = true;
	assert(diag_edges(&seen, &s) == 1u << DIAG_NO_CELL);
	/* Searching from no cell is not a lost camp. */
	s.no_cell = false;
	s.searching = true;
	assert(diag_edges(&seen, &s) == 0);
	assert(!strcmp(diag_kind_name(DIAG_LU_FAILED), "lu-failed"));
	assert(!strcmp(diag_kind_name(DIAG_KINDS), "?"));
}

int main(void) {
	check_limit();
	check_edges();
	return 0;
}
