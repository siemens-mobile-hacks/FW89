/* SPDX-License-Identifier: MIT */
/* The transceiver from the phone's calibration (rf_detect.h, D128). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "eelite.h"
#include "rf_detect.h"

#define EELITE_SUBRANGE_STEP 307u /* version 1, 12 bytes */
#define EEFULL_SUBRANGE      5436u /* version 1, 20 bytes */
#define R7_SUBRANGE_MAX      63u   /* six bits */

static uint16_t u16(const uint8_t *p) {
	return (uint16_t)(p[0] | p[1] << 8);
}

/* EELITE 307 as the E71 stock's AFC output 2 takes it: its step (u16 +2) non-zero. */
static bool step_block(const uint8_t *eelite, uint32_t size) {
	struct eelite_block b;

	if (!eelite || eelite_find(eelite, size, EELITE_SUBRANGE_STEP, &b) != 0)
		return false;
	return b.version == 1 && b.size == 12 && u16(b.data + 2) != 0;
}

/* EEFULL 5436 with the stock's checks (lowest below highest, calibrated and start in between),
 * and the range inside R7's field. */
static bool range_block(const uint8_t *eefull, uint32_t size, struct rf_detect *out) {
	uint8_t buf[20], version;
	uint32_t len;

	if (!eefull || eefull_read(eefull, size, EEFULL_SUBRANGE, buf, sizeof(buf), &len, &version) != 0)
		return false;
	if (version != 1 || len != sizeof(buf))
		return false;
	out->low = u16(buf + 0x0C);
	out->high = u16(buf + 0x0E);
	out->calibrated = u16(buf + 0x10);
	out->start = u16(buf + 0x12);
	return out->low < out->high && out->high <= R7_SUBRANGE_MAX && out->calibrated >= out->low &&
	       out->calibrated <= out->high && out->start >= out->low && out->start <= out->high;
}

void rf_detect(const uint8_t *eelite, uint32_t eelite_size, const uint8_t *eefull,
        uint32_t eefull_size, struct rf_detect *out) {
	struct rf_detect d = {.chip = HAL_RF_BRIGHT6PLA};

	if (!step_block(eelite, eelite_size) || !range_block(eefull, eefull_size, &d))
		d = (struct rf_detect){.chip = HAL_RF_HD155153NP};
	*out = d;
}
