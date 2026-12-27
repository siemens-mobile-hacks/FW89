/* SPDX-License-Identifier: MIT */
#include <platform/start_piece.h>

#include <stdint.h>
#include <string.h>

/* tools/sgold/contract.py */
#define START        0xA0080000u
#define CONTRACT     0xE0u
#define NUMBER       0xE4u /* in the Start */
#define BODY_NEEDS   0xE6u /* in this image's header */

extern const uint8_t _fw89_header[];

static unsigned half(const uint8_t *p) {
	return p[0] | (unsigned)p[1] << 8;
}

unsigned platform_start_piece(unsigned *needed) {
	const uint8_t *start = (const uint8_t *)START;
	*needed = half(_fw89_header + BODY_NEEDS);
	return memcmp(start + CONTRACT, "STRT", 4) ? 0 : half(start + NUMBER);
}
