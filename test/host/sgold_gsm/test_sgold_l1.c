/* SPDX-License-Identifier: MIT */
/* Layer 1's pipe to the SGOLD's DSP (platform/dsp/sgold_l1.c): the mailbox order, wrong answers,
 * and a DSP that stops answering, from a thread's command and from the interrupt's. */
#include <errno.h>
#include <string.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <platform/dsp.h>

#include "check.h"
#include "dsp_internal.h"
#include "hang.h"
#include "sgold_internal.h"

static uint16_t shared[64];
static uint32_t flags, now_us;
static bool answers = true, sound;
static uint16_t error; /* added to the answer */
static bool unused = true, stopped;
static unsigned int signals, hangs, boots, wakes;
static enum dsp_restart_reason hang_reason;

uint16_t hal_dsp_shared_get(unsigned int w) {
	return shared[w];
}
void hal_dsp_shared_set(unsigned int w, uint16_t v) {
	CHECK(!flags); /* never while the DSP reads it */
	shared[w] = v;
}
void hal_dsp_shared_write(unsigned int w, const uint16_t *src, size_t n) {
	CHECK(!flags);
	memcpy(shared + w, src, n * 2);
}
void hal_dsp_flags_set(uint16_t f) {
	flags |= f;
}
uint16_t hal_dsp_flags(void) {
	CHECK(!stopped); /* nothing is read without its clock */
	return (uint16_t)flags;
}
void hal_dsp_signal(uint16_t f) {
	CHECK_INT(f, 1);
	CHECK_INT(flags, 1); /* the flag first */
	signals++;
	if (answers) {
		shared[5] = (uint16_t)(-shared[5] + error);
		flags = 0;
	}
}
uint64_t hal_time_us(void) {
	return now_us += 100;
}
uint32_t hal_stm_us(void) {
	return now_us;
}
hal_irqstate_t hal_irq_save(void) {
	return 0;
}
void hal_irq_restore(hal_irqstate_t s) {
	(void)s;
}
void hal_log(enum hal_log_level level, const char *fmt, ...) {
	(void)level, (void)fmt;
}
/* platform/dsp/sgold_dsp.c: its clock and its restart are test_sgold_hang.c's. */
int dsp_power_hold(void) {
	if (dsp_hang.hung) {
		boots++;
		flags = 0;
		dsp_hang_over(hal_time_us());
	}
	return 0;
}
void dsp_hang_log(void) {
}
bool dsp_l1_alone(void) {
	return !sound;
}
bool dsp_l1_rest(bool rest) {
	CHECK(!rest);
	wakes++;
	return false;
}
bool sgold_dsp_stopped(void) {
	return stopped;
}
bool sgold_dsp_unused(void) {
	return unused;
}

static void on_restart(void *ctx, enum dsp_restart_event event, enum dsp_restart_reason why) {
	(void)ctx;
	CHECK_INT(event, DSP_EVENT_HUNG);
	hangs++;
	hang_reason = why;
}

int main(void) {
	const uint16_t p[] = {1, 2, 3};

	dsp_on_restart(on_restart, NULL);
	dsp_hang.armed = true;
	CHECK_INT(dsp_l1_command(DSP_PIPE_RESERVED, 7, p, 3), 0);
	CHECK(shared[5] == (uint16_t)-7 && !memcmp(shared + 6, p, sizeof(p)));
	CHECK_INT(dsp_l1_command(DSP_PIPE_CONFIG, 7, p, 3), -EINVAL);
	error = 1;
	CHECK_INT(dsp_l1_command(DSP_PIPE_RESERVED, 7, p, 3), -EIO);
	error = 0;
	CHECK_INT(hangs, 0);

	/* IDLE would stop a sound. */
	signals = 0;
	sound = true;
	CHECK_INT(dsp_l1_command(DSP_PIPE_RESERVED, DSP_CMD_IDLE, NULL, 0), 0);
	CHECK_INT(signals, 0);
	sound = false;
	CHECK_INT(dsp_l1_command(DSP_PIPE_RESERVED, DSP_CMD_IDLE, NULL, 0), 0);
	CHECK_INT(signals, 1);

	/* The stop's, unless layer 1 has woken up. */
	CHECK_INT(sgold_l1_idle(), 0);
	unused = false;
	CHECK_INT(sgold_l1_idle(), -EBUSY);
	CHECK_INT(signals, 2);
	unused = true;
	CHECK(!dsp_irq_pending(DSP_PIPE_RESERVED));

	stopped = true;
	CHECK(!dsp_irq_pending(DSP_PIPE_RESERVED));
	stopped = false;

	/* Every command but the interrupt's IDLE wakes the DSP. */
	wakes = 0;
	CHECK_INT(dsp_irq_send(DSP_PIPE_RESERVED, DSP_CMD_IDLE, NULL, 0), 0);
	CHECK_INT(wakes, 0);
	CHECK_INT(dsp_irq_send(DSP_PIPE_RESERVED, 13, NULL, 0), 0);
	CHECK_INT(wakes, 1);

	/* The interrupt's: one at a time, the answer later. */
	answers = false;
	CHECK_INT(dsp_irq_send(DSP_PIPE_RESERVED, 6, p, 3), 0);
	CHECK(dsp_irq_pending(DSP_PIPE_RESERVED));
	CHECK_INT(dsp_irq_send(DSP_PIPE_RESERVED, 6, p, 3), -EBUSY);
	CHECK_INT(dsp_irq_reply(DSP_PIPE_RESERVED), -EBUSY);
	shared[5] = (uint16_t)-6;
	flags = 0;
	CHECK_INT(dsp_irq_reply(DSP_PIPE_RESERVED), 0);
	shared[5] = 6;
	CHECK_INT(dsp_irq_reply(DSP_PIPE_RESERVED), -EIO);

	/* A command nobody takes: hung once it is late, once, and nothing is sent any more. */
	CHECK_INT(dsp_power_hold(), 0);
	CHECK_INT(dsp_irq_send(DSP_PIPE_RESERVED, 6, p, 3), 0);
	CHECK(dsp_irq_pending(DSP_PIPE_RESERVED));
	CHECK_INT(hangs, 0);
	now_us += 1000000;
	CHECK(dsp_irq_pending(DSP_PIPE_RESERVED) && dsp_irq_pending(DSP_PIPE_RESERVED));
	CHECK_INT(hangs, 1);
	CHECK_INT(hang_reason, DSP_RESTART_IRQ);
	signals = 0;
	flags = 0;
	CHECK_INT(dsp_l1_command(DSP_PIPE_RESERVED, 7, p, 3), -EIO);
	CHECK_INT(dsp_irq_send(DSP_PIPE_RESERVED, 6, p, 3), -EBUSY);
	CHECK_INT(signals, 0);

	/* The next hold restarts it. */
	answers = true;
	CHECK_INT(dsp_power_hold(), 0);
	CHECK_INT(boots, 1);
	CHECK_INT(dsp_l1_command(DSP_PIPE_RESERVED, 7, p, 3), 0);

	/* A thread's commands: three in a row, an answer in between starts over. */
	for (int i = 0; i < 2; i++) {
		for (unsigned int k = 0; k + 1 < DSP_HANG_TIMEOUTS; k++) {
			answers = false;
			CHECK_INT(dsp_l1_command(DSP_PIPE_RESERVED, 7, p, 3), -ETIMEDOUT);
			answers = true;
			flags = 0;
		}
		CHECK_INT(hangs, 1);
		if (!i)
			CHECK_INT(dsp_l1_command(DSP_PIPE_RESERVED, 7, p, 3), 0);
	}
	answers = false;
	CHECK_INT(dsp_l1_command(DSP_PIPE_RESERVED, 7, p, 3), -ETIMEDOUT);
	CHECK_INT(hangs, 2);
	CHECK_INT(hang_reason, DSP_RESTART_TIMEOUTS);
	return check_result("test_sgold_l1");
}
