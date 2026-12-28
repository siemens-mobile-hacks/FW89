/* SPDX-License-Identifier: MIT */
/* hal/tpu's stock timing limits (doc/hw/gsm-l1-dsp.md fact 49): the frame, mid-frame and commit
 * interrupts' lateness, with layer 1's mid-frame step at 0x2300. */
#include <hal/tpu.h>

#include "../../../hal/src/tpu/bank.h"
#include "../lib/check.h"

static void changed_events(void) {
	struct tpu_bank banks[2] = {0};
	struct hal_tpu_event e = {.op = 1, .group = 3, .tick = 598, .triggers = 8};

	CHECK(tpu_event_changed(&banks[0], 0, &e));
	banks[0].count = 1;
	CHECK(!tpu_event_changed(&banks[0], 0, &e));
	CHECK(tpu_event_changed(&banks[1], 0, &e));
	e.tick++;
	CHECK(tpu_event_changed(&banks[0], 0, &e));
	e.triggers ^= 1u << 25;
	CHECK(tpu_event_changed(&banks[0], 0, &e));
	e.group++;
	CHECK(tpu_event_changed(&banks[0], 0, &e));
	e.op++;
	CHECK(tpu_event_changed(&banks[0], 0, &e));
	CHECK(!tpu_event_changed(&banks[0], 0, &e));
	banks[0].count = 0;
	CHECK(tpu_event_changed(&banks[0], 0, &e));
}

int main(void) {
	changed_events();
	CHECK(!hal_tpu_frame_late(2166) && hal_tpu_frame_late(2167));
	CHECK(hal_tpu_mid_late(20, 9000) && !hal_tpu_mid_late(9000, 9000));
	CHECK(!hal_tpu_mid_late(9900, 9000) && hal_tpu_mid_late(9901, 9000));
	CHECK(hal_tpu_mid_late(0, 0x2300));
	CHECK(!hal_tpu_mid_late(0x2300, 0x2300));
	CHECK(!hal_tpu_commit_late(9899, 9999, 0) && hal_tpu_commit_late(9900, 9999, 0));
	/* Neighbour search moves INT1 and the frame end together, first early, then late. */
	CHECK(!hal_tpu_commit_late(7951, 9999, 8052));
	CHECK(hal_tpu_commit_late(7952, 9999, 8052));
	CHECK(!hal_tpu_commit_late(10908, 9999, 11948));
	CHECK(!hal_tpu_commit_late(11847, 9999, 11948));
	CHECK(hal_tpu_commit_late(11848, 9999, 11948));
	CHECK(hal_tpu_commit_late(10908, 9999, 0));
	return check_result("test_tpu_late");
}
