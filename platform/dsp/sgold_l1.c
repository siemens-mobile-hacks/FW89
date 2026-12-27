/* SPDX-License-Identifier: MIT */
/*
 * Layer 1's command pipe of the SGOLD's DSP (doc/hw/gsm-l1-sgold.md fact 2: shared word 05, COM
 * flag 0), with the interface of the SGOLD2's DSP manager (platform/dsp.h). One owner at a time: a
 * thread for the set-up, the frame interrupt afterwards. The DSP's stop sends its IDLE here too. The
 * sound's pipes are sgold_transfer()'s.
 */
#include <errno.h>
#include <stdint.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <platform/dsp.h>

#include "dsp_internal.h"
#include "hang.h"
#include "sgold_internal.h"

#define PIPE       0x05u
#define FLAG       1u
#define TIMEOUT_US 20000u

static volatile bool thread;      /* a thread's command is in the slot */
static volatile bool sent;        /* the interrupt's is in it, its answer not seen yet */
static volatile uint16_t sent_id; /* the interrupt's last */
static volatile uint32_t sent_at;
bool sgold_l1_idled;

/* Interrupts off. */
static void submit(uint16_t id, const uint16_t *params, size_t n) {
	sgold_l1_idled = id == DSP_CMD_IDLE;
	hal_dsp_shared_set(PIPE, id);
	if (n)
		hal_dsp_shared_write(PIPE + 1u, params, n);
	hal_dsp_flags_set(FLAG);
	hal_dsp_signal(FLAG);
}

static bool flag_clears(void) {
	uint64_t start = hal_time_us();

	while (hal_dsp_flags() & FLAG)
		if (hal_time_us() - start > TIMEOUT_US)
			return false;
	return true;
}

/* The caller has set `thread`: the interrupt sends nothing meanwhile. */
static int command(uint16_t id, const uint16_t *params, size_t n) {
	if (!flag_clears()) {
		dsp_hang_timeout(DSP_PIPE_RESERVED, id, "pipe never free");
		return -ETIMEDOUT;
	}
	hal_irqstate_t s = hal_irq_save();

	submit(id, params, n);
	hal_irq_restore(s);
	if (!flag_clears()) {
		dsp_hang_timeout(DSP_PIPE_RESERVED, id, "flag not cleared");
		return -ETIMEDOUT;
	}
	dsp_hang_answer(DSP_PIPE_RESERVED);
	return hal_dsp_shared_get(PIPE) == (uint16_t)-id ? 0 : -EIO;
}

int dsp_l1_command(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n) {
	if (pipe != DSP_PIPE_RESERVED || n > DSP_PIPE_PARAMS)
		return -EINVAL;
	if (dsp_hang.hung)
		return -EIO;
	/* IDLE can stop a sound that runs for good, as on the SGOLD2 (doc/hw/dsp-boot.md fact 31). */
	if (id == DSP_CMD_IDLE && !dsp_l1_alone())
		return 0;

	thread = true;
	dsp_l1_rest(false);
	const int ret = command(id, params, n);
	thread = false;
	if (ret == -EIO)
		hal_log(HAL_LOG_WARN, "sgold: DSP command %u answered %04x", id, hal_dsp_shared_get(PIPE));
	return ret;
}

int sgold_l1_idle(void) {
	thread = true;
	const int ret = sgold_dsp_unused() ? command(DSP_CMD_IDLE, NULL, 0) : -EBUSY;
	thread = false;
	return ret;
}

int dsp_irq_send(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n) {
	if (pipe != DSP_PIPE_RESERVED || n > DSP_PIPE_PARAMS)
		return -EINVAL;
	hal_irqstate_t s = hal_irq_save();
	int ret = -EBUSY;

	if (!dsp_irq_pending(pipe)) {
		if (id != DSP_CMD_IDLE)
			dsp_l1_rest(false);
		sent = true;
		sent_id = id;
		sent_at = hal_stm_us();
		submit(id, params, n);
		ret = 0;
	}
	hal_irq_restore(s);
	return ret;
}

bool dsp_irq_pending(enum dsp_pipe pipe) {
	if (dsp_hang.hung || thread)
		return true;
	if (!sent && sgold_dsp_stopped())
		return false;
	if (!(hal_dsp_flags() & FLAG)) {
		if (sent)
			dsp_hang_answer(pipe);
		sent = false;
		return false;
	}
	if (hal_stm_us() - sent_at > DSP_HANG_TIMEOUTS * TIMEOUT_US)
		dsp_hang_mark(DSP_RESTART_IRQ, pipe, sent_id, "interrupt's flag not cleared");
	return true;
}

int dsp_irq_reply(enum dsp_pipe pipe) {
	if (dsp_irq_pending(pipe))
		return -EBUSY;
	return hal_dsp_shared_get(PIPE) == (uint16_t)-sent_id ? 0 : -EIO;
}
