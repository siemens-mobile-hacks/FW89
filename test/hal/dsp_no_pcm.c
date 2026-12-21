/* SPDX-License-Identifier: MIT */
#include <platform/dsp.h>

/* No player shares the DSP in the bare Layer 1 suite, so even IDLE goes straight through. */
int dsp_l1_command(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n) {
	return dsp_command(pipe, id, params, n);
}
