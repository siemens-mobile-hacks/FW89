/* SPDX-License-Identifier: MIT */
/* services/powerd/src/sleep_hangs.h over the starts of one phone. */
#include "../lib/check.h"
#include "sleep_hangs.h"

#define BUILD   0xF2345678u
#define ANOTHER 0xF2345679u

int main(void) {
	int32_t kept = sleep_hangs_next(0, BUILD, false);

	CHECK_INT(kept, 0);
	kept = sleep_hangs_next(kept, BUILD, true);
	CHECK(kept > 0);
	CHECK_INT(sleep_hangs_count(kept, BUILD), 1);
	kept = sleep_hangs_next(kept, BUILD, false); /* the run without a sleep after it */
	CHECK_INT(sleep_hangs_count(kept, BUILD), 1);
	kept = sleep_hangs_next(kept, BUILD, true);
	CHECK_INT(sleep_hangs_count(kept, BUILD), SLEEP_HANGS_MAX);
	CHECK_INT(sleep_hangs_count(kept, ANOTHER), 0);
	CHECK_INT(sleep_hangs_next(kept, ANOTHER, false), 0);
	for (int i = 0; i < 20; i++)
		kept = sleep_hangs_next(kept, BUILD, true);
	CHECK_INT(sleep_hangs_count(kept, BUILD), 7);
	return check_result("test_sleep_hangs");
}
