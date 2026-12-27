/* SPDX-License-Identifier: MIT */
/*
 * The microphone: blocks that the DSP's recorder hands over, each with a COM flag and an interrupt
 * (INT_TOMCU3), go into a ring that a reader waits on. A block that finds the flag still set is lost,
 * so the interrupt copies it at once. What a block holds and how the recorder is started and stopped
 * is the family's (struct mic_port): mic_pcm.c on SGOLD2, sgold_mic.c on SGOLD.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/dsp.h>

#include "dsp_internal.h"
#include "mic_internal.h"

static struct {
	hal_mutex_t lock;
	bool lock_ready;
	bool running;
	volatile bool armed; /* the interrupt takes blocks */
	uint32_t restarts;
	unsigned int rate;
	hal_sem_t ready;
	volatile unsigned int wr, rd; /* blocks since the start */
	unsigned int pos;             /* words read of block rd */
	uint64_t last_us;
	volatile struct dsp_mic_stats stats;
} mic;

static void enter(void) {
	hal_irqstate_t irq = hal_irq_save();
	if (!mic.lock_ready) {
		hal_mutex_init(&mic.lock);
		mic.lock_ready = true;
	}
	hal_irq_restore(irq);
	hal_mutex_lock(&mic.lock);
}

static void take(const struct mic_block *b) {
	const uint64_t start = hal_time_us();
	const uint64_t now = start - b->younger * (uint64_t)(mic_port->samples * 1000u / (mic.rate / 1000u));
	const uint32_t step = mic.last_us ? (uint32_t)(now - mic.last_us) : 0;

	mic.stats.lost += b->lost;
	if (mic.wr - mic.rd < mic_port->blocks) {
		const unsigned int at = mic.wr % mic_port->blocks;

		hal_dsp_shared_read(b->at, mic_port->ring + at * mic_port->words, mic_port->words);
		mic_port->time[at] = now;
		mic.wr = mic.wr + 1;
		hal_sem_post(&mic.ready);
	} else {
		mic.stats.lost++;
	}
	mic_port_taken();
	const uint32_t took = (uint32_t)(hal_time_us() - start);

	mic.stats.blocks++;
	if (took > mic.stats.max_copy_us)
		mic.stats.max_copy_us = took;
	if (step > mic_port->samples * 1000u / (mic.rate / 1000u) + mic_port->late_us)
		mic.stats.late++;
	if (step && (!mic.stats.min_step_us || step < mic.stats.min_step_us))
		mic.stats.min_step_us = step;
	if (step > mic.stats.max_step_us)
		mic.stats.max_step_us = step;
	mic.last_us = now;
}

bool dsp_mic_request(void) {
	struct mic_block b;

	if (!mic.armed)
		return false;
	while (mic_port_block(&b))
		take(&b);
	return true;
}

static void teardown(bool command) {
	mic.armed = false;
	mic_port_stop(command);
	hal_sem_destroy(&mic.ready);
	mic_port_release();
	mic.running = false;
}

int dsp_mic_start(unsigned int rate, enum audio_output input) {
	enter();
	int ret = mic.running ? -EBUSY : !mic_port_rate(rate) ? -ENOTSUP : mic_port_hold();
	if (ret == 0) {
		const uint32_t starts = mic.stats.starts;

		mic.running = true;
		mic.restarts = dsp_restart_count();
		mic.rate = mic_port->rate ? mic_port->rate : rate;
		mic.wr = mic.rd = mic.pos = 0;
		mic.last_us = 0;
		memset((void *)&mic.stats, 0, sizeof(mic.stats));
		mic.stats.starts = starts;
		mic.stats.rate = mic.rate;
		hal_sem_init(&mic.ready, 0);
		hal_dsp_flags_clear(mic_port->flag);
		ret = mic_port_route(rate, input);
		if (ret == 0) {
			mic.armed = true;
			ret = mic_port_start();
		}
		if (ret < 0)
			teardown(false);
		else
			mic.stats.starts++;
	}
	hal_mutex_unlock(&mic.lock);
	return ret;
}

int mic_read(uint16_t *words, size_t cap, uint32_t *age_us, unsigned int timeout_ms) {
	enter();
	int ret = mic.running && cap ? 0 : -EINVAL;
	const uint64_t until = hal_time_us() + (uint64_t)timeout_ms * 1000u;

	while (ret == 0) {
		if (dsp_restart_count() != mic.restarts) {
			ret = -EIO;
			break;
		}
		if (mic.rd != mic.wr) {
			const unsigned int at = mic.rd % mic_port->blocks;
			const size_t left = mic_port->words - mic.pos, n = cap < left ? cap : left;

			memcpy(words, mic_port->ring + at * mic_port->words + mic.pos, n * sizeof(*words));
			mic.pos += (unsigned int)n;
			if (age_us)
				*age_us = (uint32_t)(hal_time_us() - mic_port->time[at]) +
				          (mic_port->words - mic.pos) * 1000u / (mic.rate / 1000u);
			if (mic.pos == mic_port->words) {
				mic.pos = 0;
				mic.rd = mic.rd + 1;
			}
			ret = (int)n;
			break;
		}
		const uint64_t now = hal_time_us();

		if (now >= until) {
			mic.stats.timeouts++;
			ret = -ETIMEDOUT;
			break;
		}
		hal_sem_timedwait(&mic.ready, (uint32_t)((until - now + 999u) / 1000u));
	}
	hal_mutex_unlock(&mic.lock);
	return ret;
}

int dsp_mic_read(int16_t *pcm, size_t cap, uint32_t *age_us, unsigned int timeout_ms) {
	return mic_read((uint16_t *)pcm, cap, age_us, timeout_ms);
}

int dsp_mic_stop(void) {
	enter();
	bool running = mic.running;
	if (running)
		teardown(dsp_restart_count() == mic.restarts);
	hal_mutex_unlock(&mic.lock);
	return running ? 0 : -EINVAL;
}

void dsp_mic_get_stats(struct dsp_mic_stats *out) {
	hal_irqstate_t irq = hal_irq_save();
	memcpy(out, (const void *)&mic.stats, sizeof(*out));
	hal_irq_restore(irq);
}
