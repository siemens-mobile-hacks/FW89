/* SPDX-License-Identifier: MIT */
/*
 * Which RF transceiver the phone has, from its calibration (D130, doc/hw/gsm-l1-rf-bright6pla.md
 * fact 23): the Bright 6PLA when the EELITE and EEFULL regions hold the Bright's AFC sub-range
 * blocks as its stock driver requires them (fact 15), otherwise the HD155153NP. Read only.
 */
#pragma once

#include <stdint.h>

#include <hal/rf.h>

/* Why the chip is the one it is: the first check that failed, or RF_DETECT_BRIGHT. */
enum rf_detect_why {
	RF_DETECT_BRIGHT,
	RF_DETECT_NO_STEP,      /* no EELITE 307 */
	RF_DETECT_BAD_STEP,     /* EELITE 307 not version 1, 12 bytes, or its step 0 */
	RF_DETECT_NO_RANGE,     /* no EEFULL 5436 */
	RF_DETECT_BAD_RANGE,    /* EEFULL 5436 not version 1, 20 bytes */
	RF_DETECT_RANGE_VALUES, /* its sub-ranges out of order or past R7's six bits */
	RF_DETECT_WHYS
};

struct rf_detect {
	enum hal_rf_chip chip;
	enum rf_detect_why why;
	/* The Bright's EEFULL 5436: the sub-range range, the one EELITE 306's curve was calibrated
	 * at and the start one (R7). Zero for the HD155153NP. */
	uint16_t low, high, calibrated, start;
};

void rf_detect(const uint8_t *eelite, uint32_t eelite_size, const uint8_t *eefull,
        uint32_t eefull_size, struct rf_detect *out);
/* A few words for the log: "eelite 307 missing" and the like. */
const char *rf_detect_why_name(enum rf_detect_why why);
