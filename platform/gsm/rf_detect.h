/* SPDX-License-Identifier: MIT */
/*
 * Which RF transceiver the phone has, from its calibration (D128, doc/hw/gsm-l1-rf-bright6pla.md
 * fact 23): the Bright 6PLA when the EELITE and EEFULL regions hold the Bright's AFC sub-range
 * blocks as its stock driver requires them (fact 15), otherwise the HD155153NP. Read only.
 */
#pragma once

#include <stdint.h>

#include <hal/rf.h>

struct rf_detect {
	enum hal_rf_chip chip;
	/* The Bright's EEFULL 5436: the sub-range range, the one EELITE 306's curve was calibrated
	 * at and the start one (R7). Zero for the HD155153NP. */
	uint16_t low, high, calibrated, start;
};

void rf_detect(const uint8_t *eelite, uint32_t eelite_size, const uint8_t *eefull,
        uint32_t eefull_size, struct rf_detect *out);
