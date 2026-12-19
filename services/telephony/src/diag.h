/* SPDX-License-Identifier: MIT */
/*
 * The events after which the service logs its state and report by itself (telephony.c,
 * telephony_diag_event()), and the rules that keep a phone failing for hours from filling the
 * log: diag.c, plain C for the host tests.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <siegsm/l23/osmo_l23_status.h>

enum telephony_diag_kind {
	DIAG_LU_FAILED,     /* a location update ended without one (T3211 started) */
	DIAG_LU_REJECTED,   /* the network rejected it: limited service */
	DIAG_ATTACH_FAILED, /* a GPRS attach ended without one (T3310 timeouts, a reject) */
	DIAG_COVERAGE_LOST, /* the camp was lost: searching again */
	DIAG_NO_CELL,       /* a search ended with no cell to camp on */
	DIAG_DIAL_REFUSED,
	DIAG_SMS_REFUSED,
	DIAG_USSD_REFUSED,
	DIAG_TX_REFUSED,    /* transmitting refused at the start, or the setting's "on" refused */
	DIAG_KINDS
};

const char *diag_kind_name(enum telephony_diag_kind kind);

/* The first event of a kind is logged, then at most one every DIAG_GAP_MS. */
#define DIAG_GAP_MS (10u * 60u * 1000u)

struct diag_limit {
	bool seen;
	uint64_t last_ms;    /* when the last logged one came */
	uint32_t suppressed; /* held back since then */
};

/* Whether the event at now_ms is logged; if so, *suppressed is how many of the kind were held
   back since the last one logged (and the count starts again). */
bool diag_limit_take(struct diag_limit *l, uint64_t now_ms, uint32_t *suppressed);

/* What the last poll saw of the stack (osmo_l23_state()). */
struct diag_seen {
	bool valid;
	bool camped, lu_waiting, limited, no_cell, searching;
	uint32_t attach_failures;
};

/* The events (bits 1 << enum telephony_diag_kind) between the last poll's state and now's,
   which then becomes the last. The first state seen gives none. */
unsigned diag_edges(struct diag_seen *seen, const struct l23_state *now);
