/* SPDX-License-Identifier: MIT */
/*
 * Layer 1's command pipe of the SGOLD's DSP (doc/hw/gsm-l1-sgold.md fact 2: shared word 05, COM
 * flag 0), with the interface of the SGOLD2's DSP manager (platform/dsp.h). One owner at a time: a
 * thread for the set-up, the frame interrupt afterwards. The sound's pipes are sgold_transfer()'s.
 */
#include <errno.h>
#include <stdint.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <platform/dsp.h>

#include "dsp_internal.h"
#include "sgold_internal.h"

#define PIPE       0x05u
#define FLAG       1u
#define TIMEOUT_US 20000u

static struct {
	void (*fn)(void *ctx, enum dsp_restart_event event, enum dsp_restart_reason why);
	void *ctx;
} subscriber;
static volatile bool hung;
static volatile bool thread;      /* a thread's command is in the slot */
static volatile uint16_t sent_id; /* the interrupt's last */
static volatile uint32_t sent_at;
static volatile uint32_t holds;

void dsp_on_restart(
        void (*fn)(void *ctx, enum dsp_restart_event event, enum dsp_restart_reason why),
        void *ctx) {
	subscriber.fn = fn;
	subscriber.ctx = ctx;
}

const char *dsp_restart_reason_name(enum dsp_restart_reason why) {
	switch (why) {
		case DSP_RESTART_TIMEOUTS:
			return "commands unanswered";
		case DSP_RESTART_IRQ:
			return "layer 1's command unanswered";
		default:
			return "?";
	}
}

/* FW89 can't boot this DSP again, so it stays without layer 1 until the phone restarts. */
static void mark_hung(uint16_t id, enum dsp_restart_reason why) {
	if (hung)
		return;
	hung = true;
	hal_log(HAL_LOG_ERR, "sgold: DSP hung at command %u, word %04x", id, hal_dsp_shared_get(PIPE));
	if (subscriber.fn)
		subscriber.fn(subscriber.ctx, DSP_EVENT_HUNG, why);
}

/* Interrupts off. */
static void submit(uint16_t id, const uint16_t *params, size_t n) {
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

int dsp_l1_command(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n) {
	if (pipe != DSP_PIPE_RESERVED || n > DSP_PIPE_PARAMS)
		return -EINVAL;
	if (hung)
		return -EIO;
	/* IDLE can stop a sound that runs for good, as on the SGOLD2 (doc/hw/dsp-boot.md fact 31). */
	if (id == DSP_CMD_IDLE && !dsp_l1_alone())
		return 0;
	thread = true;

	int ret = -ETIMEDOUT;

	if (flag_clears()) {
		hal_irqstate_t s = hal_irq_save();

		submit(id, params, n);
		hal_irq_restore(s);
		if (flag_clears())
			ret = hal_dsp_shared_get(PIPE) == (uint16_t)-id ? 0 : -EIO;
	}
	if (ret == -ETIMEDOUT)
		mark_hung(id, DSP_RESTART_TIMEOUTS);
	else if (ret < 0)
		hal_log(HAL_LOG_WARN, "sgold: DSP command %u answered %04x", id, hal_dsp_shared_get(PIPE));
	thread = false;
	return ret;
}

int dsp_irq_send(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n) {
	if (pipe != DSP_PIPE_RESERVED || n > DSP_PIPE_PARAMS)
		return -EINVAL;
	hal_irqstate_t s = hal_irq_save();
	int ret = -EBUSY;

	if (!dsp_irq_pending(pipe)) {
		sent_id = id;
		sent_at = hal_stm_us();
		submit(id, params, n);
		ret = 0;
	}
	hal_irq_restore(s);
	return ret;
}

bool dsp_irq_pending(enum dsp_pipe pipe) {
	(void)pipe;
	if (hung || thread)
		return true;
	if (!(hal_dsp_flags() & FLAG))
		return false;
	if (hal_stm_us() - sent_at > DSP_HANG_TIMEOUTS * TIMEOUT_US)
		mark_hung(sent_id, DSP_RESTART_IRQ);
	return true;
}

int dsp_irq_reply(enum dsp_pipe pipe) {
	if (dsp_irq_pending(pipe))
		return -EBUSY;
	return hal_dsp_shared_get(PIPE) == (uint16_t)-sent_id ? 0 : -EIO;
}

int dsp_power_hold(void) {
	int ret = dsp_init();

	if (ret == 0 && hung)
		ret = -EIO;
	if (ret == 0)
		holds++;
	return ret;
}

void dsp_power_release(void) {
	if (holds)
		holds--;
}

bool dsp_l1_alone(void) {
	return !sgold_ima_running() && !dsp_midi_running() && !sgold_mic_running();
}
