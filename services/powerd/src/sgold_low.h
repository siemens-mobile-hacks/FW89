/* SPDX-License-Identifier: MIT */
/*
 * The SGOLD phones' low and empty tests (doc/powerd.md, "SGOLD battery protection"). Pure. No
 * stock cut-off of an SGOLD phone is known: the thresholds are FW89's, below the S66's 0 % (3550 mV,
 * doc/hw/sgold-s66-power.md) and at the lowest of the SGOLD2 boards' (boards/<board>.toml).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SGOLD_LOW_WINDOW    5    /* readings in the median */
#define SGOLD_CUTOFF_MV     3450 /* without load */
#define SGOLD_FLOOR_MV      3180 /* at any load */
#define SGOLD_START_MIN_MV  3200 /* a normal start needs more (doc/hw/sgold-s66-power.md fact S3) */
#define SGOLD_LOW_CLEAR_PCT 20   /* low until the level is back here (3700 mV; low is below 3676) */

struct sgold_low {
	uint16_t win[SGOLD_LOW_WINDOW];
	unsigned int n, at;
	uint16_t median; /* 0 before the first full window */
	bool loaded;
	bool rest_on, floor_on; /* the condition holds since rest_ms, floor_ms */
	uint32_t rest_ms, floor_ms;
	bool low;
	bool empty; /* kept until a supply charges */
};

/* One reading, with the screen lit or playback (loaded) or not. supplied: a supply charges, which
   ends "low" and "empty". */
void sgold_low_add(struct sgold_low *l, int mv, bool loaded, bool supplied, uint32_t now_ms);
/* The level for policy_battery(): above POLICY_LOW_PERCENT until the readings are settled. */
int sgold_low_level(const struct sgold_low *l);
