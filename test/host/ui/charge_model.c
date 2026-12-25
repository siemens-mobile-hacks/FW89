/* SPDX-License-Identifier: MIT */
/* powerd's charging diagnostics at their longest, for test/ui/errors.walk. */
#include <powerd/powerd.h>

int __wrap_ui_power_charge_diag(struct powerd_charge_diag *d, struct powerd_charge_history *h);

int __wrap_ui_power_charge_diag(struct powerd_charge_diag *d, struct powerd_charge_history *h) {
	*d = (struct powerd_charge_diag){.state = 2, .path = 2, .code = 3, .duty = 45, .busy = 1,
	        .fault = 1, .high = 4187, .low = 4102, .board_dk = 3012, .battery_dk = 2982, .ticks = 1290,
	        .deadline = 4320, .fault_s = 5120, .target = 4180, .e = -78, .step_q = 96,
	        .duty_before = 50, .samples = 24, .in_pulse = 11, .rest_min = 120, .low_rest = 340};
	*h = (struct powerd_charge_history){.count = POWERD_CHARGE_HISTORY};
	for (unsigned i = 0; i < POWERD_CHARGE_HISTORY; i++)
		h->at[i] = (struct powerd_charge_change){
		        .s = 6000 - i * 700, .state = i % 4, .reason = i % 2, .path = i % 3, .code = i % 5};
	return 0;
}
