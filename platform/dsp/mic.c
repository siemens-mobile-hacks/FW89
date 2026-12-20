/* SPDX-License-Identifier: MIT */
/*
 * The microphone through the stock's voice memo recorder (doc/hw/dsp-audio-el71.md facts 56-58,
 * doc/hw/audio-scripts.md fact 62): the routing script's sound-recorder request powers the uplink,
 * VM_CMD starts the mask ROM's recorder, which copies each 20 ms block of the microphone's 8 kHz
 * PCM to D:3C0E and sets COM flag 0x4000. The ARM reads the block with READ_DSP and clears the
 * flag, as the stock does with its AMR frame. The recorder's work memory overlaps the XRAM of
 * FW89's DSP decoders, so the capture claims it.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/audio_route.h>
#include <platform/dsp.h>

#include "dsp_internal.h"

#define VM_CMD    25 /* DCONF_AUX in the bsp's names; the voice memo's command */
#define VM_RECORD 0x4100u /* bit 8 record; bits 12-14 the AMR mode the DSP also codes (4) */
#define VM_FLAG   0x4000u
#define VM_PCM    0x3C0Eu
#define POLL_MS   4u

static struct {
	hal_mutex_t lock;
	bool lock_ready;
	bool running;
	uint32_t restarts;
	struct dsp_mic_stats stats;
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
	return dsp_audio_command(DSP_PIPE_PCM, VM_CMD, words, 7);
}

static void teardown(bool command) {
	if (command)
		vm_command(0);
	hal_dsp_flags_clear(VM_FLAG);
	audio_route_close(AUDIO_ROUTE_RECORD);
	dsp_xram_release();
	dsp_power_release();
	mic.running = false;
}

int dsp_mic_start(void) {
	const struct audio_route_config cfg = {
	        .output = AUDIO_SPEAKER, .rate = DSP_MIC_RATE, .channels = 1, .step = 2};
	enter();
	int ret = mic.running ? -EBUSY : dsp_power_hold();
	if (ret == 0) {
		dsp_xram_claim();
		mic.running = true;
		mic.restarts = dsp_restart_count();
		hal_dsp_flags_clear(VM_FLAG);
		ret = audio_route_open(AUDIO_ROUTE_RECORD, &cfg);
		if (ret == 0)
			ret = vm_command(VM_RECORD);
		if (ret < 0)
			teardown(false);
		else
			mic.stats.starts++;
	}
	hal_mutex_unlock(&mic.lock);
	return ret;
}

int dsp_mic_read(int16_t *pcm, uint64_t *t_us, unsigned int timeout_ms) {
	enter();
	int ret = mic.running ? 0 : -EINVAL;
	uint64_t start = hal_time_us();
	while (ret == 0) {
		if (dsp_restart_count() != mic.restarts) {
			ret = -EIO;
			break;
		}
		if (hal_dsp_flags() & VM_FLAG) {
			uint64_t seen = hal_time_us();
			ret = dsp_mem_read(false, VM_PCM, (uint16_t *)pcm, DSP_MIC_BLOCK);
			hal_dsp_flags_clear(VM_FLAG);
			if (ret == 0) {
				uint32_t took = (uint32_t)(hal_time_us() - seen);
				mic.stats.blocks++;
				if (took > mic.stats.max_read_us)
					mic.stats.max_read_us = took;
				if (t_us)
					*t_us = seen;
				ret = DSP_MIC_BLOCK;
			}
			break;
		}
		if (hal_time_us() - start >= (uint64_t)timeout_ms * 1000u) {
			mic.stats.timeouts++;
			ret = -ETIMEDOUT;
			break;
		}
		hal_mutex_unlock(&mic.lock);
		hal_msleep(POLL_MS);
		hal_mutex_lock(&mic.lock);
		ret = mic.running ? 0 : -ECANCELED;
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
	enter();
	*out = mic.stats;
	hal_mutex_unlock(&mic.lock);
}
