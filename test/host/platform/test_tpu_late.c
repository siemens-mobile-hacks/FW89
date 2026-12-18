/* SPDX-License-Identifier: MIT */
/* hal/tpu's stock timing limits (doc/hw/gsm-l1-dsp.md fact 49): the frame, mid-frame and commit
 * interrupts' lateness, with layer 1's mid-frame step at 0x2300. */
#include <hal/tpu.h>

#include "../lib/check.h"

int main(void) {
	CHECK(!hal_tpu_frame_late(2166) && hal_tpu_frame_late(2167));
	CHECK(hal_tpu_mid_late(20, 9000) && !hal_tpu_mid_late(9000, 9000));
	CHECK(!hal_tpu_mid_late(9900, 9000) && hal_tpu_mid_late(9901, 9000));
	CHECK(hal_tpu_mid_late(0, 0x2300));
	CHECK(!hal_tpu_mid_late(0x2300, 0x2300));
	CHECK(!hal_tpu_commit_late(9899, 9999) && hal_tpu_commit_late(9900, 9999));
	return check_result("test_tpu_late");
}
