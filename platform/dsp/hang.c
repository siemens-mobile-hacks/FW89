/* SPDX-License-Identifier: MIT */
#include "hang.h"

#include <stddef.h>

#include <hal/os.h>

#include "dsp_internal.h"

struct dsp_hang dsp_hang;
static struct {
	void (*fn)(void *ctx, enum dsp_restart_event event, enum dsp_restart_reason why);
	void *ctx;
} subscriber;

const char *dsp_restart_reason_name(enum dsp_restart_reason why) {
	static const char *const names[] = {"none", "timeouts", "interrupt command", "wake-up",
	        "IDLE"};
	return (unsigned int)why < sizeof(names) / sizeof(names[0]) ? names[why] : "?";
}

void dsp_on_restart(void (*fn)(void *ctx, enum dsp_restart_event event,
                            enum dsp_restart_reason why),
        void *ctx) {
	hal_irqstate_t s = hal_irq_save();

	subscriber.fn = NULL;
	subscriber.ctx = ctx;
	subscriber.fn = fn;
	hal_irq_restore(s);
}

void dsp_hang_notify(enum dsp_restart_event event, enum dsp_restart_reason why) {
	void (*fn)(void *, enum dsp_restart_event, enum dsp_restart_reason) = subscriber.fn;

	if (fn)
		fn(subscriber.ctx, event, why);
}

void dsp_hang_mark(enum dsp_restart_reason why, unsigned int pipe, uint16_t id, const char *wait) {
	hal_irqstate_t s = hal_irq_save();
	bool first = dsp_hang.armed && !dsp_hang.hung;

	if (first) {
		dsp_hang.hung = true;
		dsp_hang.reason = why;
		dsp_hang.hangs++;
	}
	hal_irq_restore(s);
	if (!first)
		return;
	hal_log(HAL_LOG_ERR, "dsp: hung (%s): %u unanswered in a row, last command %u on pipe %u (%s)",
	        dsp_restart_reason_name(why),
	        dsp_hang.in_row > dsp_hang.missed[pipe] ? dsp_hang.in_row : dsp_hang.missed[pipe], id, pipe,
	        wait);
	dsp_hang_log();
	dsp_hang_notify(DSP_EVENT_HUNG, why);
}

void dsp_hang_timeout(unsigned int pipe, uint16_t id, const char *wait) {
	hal_irqstate_t s = hal_irq_save();
	unsigned int n = ++dsp_hang.in_row;
	unsigned int missed = ++dsp_hang.missed[pipe];

	hal_irq_restore(s);
	if (n >= DSP_HANG_TIMEOUTS || missed >= DSP_HANG_TIMEOUTS)
		dsp_hang_mark(DSP_RESTART_TIMEOUTS, pipe, id, wait);
}

void dsp_hang_answer(unsigned int pipe) {
	hal_irqstate_t s = hal_irq_save();
	dsp_hang.in_row = 0;
	dsp_hang.missed[pipe] = 0;
	hal_irq_restore(s);
}

void dsp_hang_over(uint64_t start) {
	dsp_hang.in_row = 0;
	for (unsigned int i = 0; i < DSP_PIPES; i++)
		dsp_hang.missed[i] = 0;
	dsp_hang.restarts++;
	dsp_hang.hung = false;
	hal_log(HAL_LOG_WARN, "dsp: restarted after hang (%s) in %lu us, restart %lu",
	        dsp_restart_reason_name(dsp_hang.reason), (unsigned long)(hal_time_us() - start),
	        (unsigned long)dsp_hang.restarts);
}

bool dsp_is_hung(void) {
	return dsp_hang.hung;
}

uint32_t dsp_restart_count(void) {
	return dsp_hang.restarts;
}
