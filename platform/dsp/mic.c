/* SPDX-License-Identifier: MIT */
/*
 * The microphone through the stock's PCM recorder (doc/hw/dsp-audio-el71.md, "Microphone"): the
 * routing script's sound-recorder request powers the uplink, VM_CMD mode 0x0010 starts the mask
 * ROM's recorder, which collects eight 160-sample frames, copies them to D:D6DB, sets COM flag 6
 * and raises INT_TOMCU3. The interrupt copies the block into a ring and clears the flag: a frame
 * that finds the flag still set is lost, and at 16 kHz the next one comes after 10 ms. The
 * samples are the converter's own, 8 or 16 kHz.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/audio_route.h>
#include <platform/dsp.h>

#include "dsp_internal.h"

#define VM_PCM_REC  0x0010u
#define VM_FLAG     (1u << 6)
#define VM_WORDS    1280u
#define RING_BLOCKS 3u /* 240 ms at 16 kHz for a reader that is held up */
/* A block later than its length by this much has lost a frame (10 ms at 16 kHz). */
#define LATE_US 6000u

struct block {
	uint64_t t_us; /* the interrupt: the last sample's time */
	int16_t pcm[VM_WORDS];
};

static struct {
	hal_mutex_t lock;
	bool lock_ready;
	bool running;
	volatile bool armed; /* the interrupt takes blocks */
	uint32_t restarts;
	unsigned int rate;
	hal_sem_t ready;
	volatile unsigned int wr, rd; /* blocks since the start */
	unsigned int pos;             /* samples read of block rd */
	uint64_t last_us;
	volatile struct dsp_mic_stats stats;
	struct block ring[RING_BLOCKS];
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

static int vm_command(uint16_t mode) {
	const uint16_t words[7] = {mode, 0x7FFF, 0, 0, 0, 0, 0};
	return dsp_audio_command(DSP_PIPE_PCM, DSP_CMD_DCONF_AUX, words, 7);
}

bool dsp_mic_request(void) {
	if (!mic.armed)
		return false;
	if (!(hal_dsp_flags() & VM_FLAG))
		return true;
	const uint64_t now = hal_time_us();
	const uint32_t step = mic.last_us ? (uint32_t)(now - mic.last_us) : 0;

	if (mic.wr - mic.rd < RING_BLOCKS) {
		struct block *b = &mic.ring[mic.wr % RING_BLOCKS];

		hal_dsp_shared_read(DSP_PCM_BUFFER, (uint16_t *)b->pcm, VM_WORDS);
		b->t_us = now;
		mic.wr = mic.wr + 1;
		hal_sem_post(&mic.ready);
	} else {
		mic.stats.lost++;
	}
	hal_dsp_flags_clear(VM_FLAG);
	const uint32_t took = (uint32_t)(hal_time_us() - now);

	mic.stats.blocks++;
	if (took > mic.stats.max_copy_us)
		mic.stats.max_copy_us = took;
	if (step > VM_WORDS * 1000u / (mic.rate / 1000u) + LATE_US)
		mic.stats.late++;
	if (step && (!mic.stats.min_step_us || step < mic.stats.min_step_us))
		mic.stats.min_step_us = step;
	if (step > mic.stats.max_step_us)
		mic.stats.max_step_us = step;
	mic.last_us = now;
	return true;
}

static void teardown(bool command) {
	mic.armed = false;
	if (command)
		vm_command(0);
	hal_dsp_flags_clear(VM_FLAG);
	audio_route_close(AUDIO_ROUTE_RECORD);
	hal_sem_destroy(&mic.ready);
	dsp_power_release();
	mic.running = false;
}

int dsp_mic_start(unsigned int rate, enum audio_output input) {
	const struct audio_route_config cfg = {
	        .output = input, .rate = rate, .channels = 1, .step = 2};
	if (rate != DSP_MIC_NARROW && rate != DSP_MIC_WIDE)
		return -ENOTSUP;
	enter();
	int ret = mic.running ? -EBUSY : dsp_power_hold();
	if (ret == 0) {
		const uint32_t starts = mic.stats.starts;

		mic.running = true;
		mic.restarts = dsp_restart_count();
		mic.rate = rate;
		mic.wr = mic.rd = mic.pos = 0;
		mic.last_us = 0;
		memset((void *)&mic.stats, 0, sizeof(mic.stats));
		mic.stats.starts = starts;
		mic.stats.rate = rate;
		hal_sem_init(&mic.ready, 0);
		hal_dsp_flags_clear(VM_FLAG);
		ret = audio_route_open(AUDIO_ROUTE_RECORD, &cfg);
		if (ret == 0) {
			mic.armed = true;
			ret = vm_command(VM_PCM_REC);
		}
		if (ret < 0)
			teardown(false);
		else
			mic.stats.starts++;
	}
	hal_mutex_unlock(&mic.lock);
	return ret;
}

int dsp_mic_read(int16_t *pcm, size_t cap, uint32_t *age_us, unsigned int timeout_ms) {
	enter();
	int ret = mic.running && cap ? 0 : -EINVAL;
	const uint64_t until = hal_time_us() + (uint64_t)timeout_ms * 1000u;

	while (ret == 0) {
		if (dsp_restart_count() != mic.restarts) {
			ret = -EIO;
			break;
		}
		if (mic.rd != mic.wr) {
			const struct block *b = &mic.ring[mic.rd % RING_BLOCKS];
			const size_t left = VM_WORDS - mic.pos, n = cap < left ? cap : left;

			memcpy(pcm, b->pcm + mic.pos, n * sizeof(*pcm));
			mic.pos += (unsigned int)n;
			if (age_us)
				*age_us = (uint32_t)(hal_time_us() - b->t_us) +
				          (VM_WORDS - mic.pos) * 1000u / (mic.rate / 1000u);
			if (mic.pos == VM_WORDS) {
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
