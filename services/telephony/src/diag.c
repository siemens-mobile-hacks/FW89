/* SPDX-License-Identifier: MIT */
/* The service's own diagnostics: which events log, and how often (diag.h). */
#include "diag.h"

const char *diag_kind_name(enum telephony_diag_kind kind) {
	static const char *const names[DIAG_KINDS] = {
		"lu-failed", "lu-rejected", "attach-failed", "coverage-lost", "no-cell",
		"dial-refused", "sms-refused", "ussd-refused", "transmit-refused",
	};
	return (unsigned)kind < DIAG_KINDS ? names[kind] : "?";
}

bool diag_limit_take(struct diag_limit *l, uint64_t now_ms, uint32_t *suppressed) {
	if (l->seen && now_ms - l->last_ms < DIAG_GAP_MS) {
		l->suppressed++;
		return false;
	}
	*suppressed = l->suppressed;
	l->seen = true;
	l->last_ms = now_ms;
	l->suppressed = 0;
	return true;
}

static bool rose(bool before, bool now) {
	return now && !before;
}

unsigned diag_edges(struct diag_seen *seen, const struct l23_state *now) {
	struct diag_seen next = {
		.valid = true,
		.camped = now->arfcn >= 0 && !now->searching && !now->no_cell,
		.lu_waiting = now->lu_waiting,
		.limited = now->limited,
		.no_cell = now->no_cell,
		.searching = now->searching,
		.attach_failures = now->attach_failures,
	};
	unsigned events = 0;

	if (seen->valid) {
		if (rose(seen->lu_waiting, next.lu_waiting))
			events |= 1u << DIAG_LU_FAILED;
		if (rose(seen->limited, next.limited))
			events |= 1u << DIAG_LU_REJECTED;
		if (next.attach_failures != seen->attach_failures)
			events |= 1u << DIAG_ATTACH_FAILED;
		if (seen->camped && rose(seen->searching, next.searching))
			events |= 1u << DIAG_COVERAGE_LOST;
		if (rose(seen->no_cell, next.no_cell))
			events |= 1u << DIAG_NO_CELL;
	}
	*seen = next;
	return events;
}
