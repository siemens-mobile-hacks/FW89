/* SPDX-License-Identifier: MIT */
/*
 * PCM output through the stock player (doc/hw/dsp-audio-el71.md "Sequence", facts 1-13, 31
 * and 42-50): mono or stereo (interleaved, left first), 640 words per block at every rate; one
 * shared buffer at D:D6DB that the DSP asks to be refilled with an interrupt, answered
 * by writing a whole block and setting flag 8. A ring of ARM-side buffers sits in front of it, so
 * the writer fills while the interrupt hands blocks over. The player starts once the shared
 * buffer and the ring are full, because the DSP asks for several blocks about 1 ms apart right
 * after the start. Missing blocks are answered with silence, because the DSP would replay the
 * old buffer otherwise. The DSP's graph and the PMIC's path come from the stock script's requests
 * (routing.c, D85); the player adds only its buffer commands.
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

#define BLOCK_MAX     640u
#define RING          4u
#define WRITE_TIMEOUT 1000u /* ms without a block request before the writer gives up */
#define TAIL_BLOCKS   6u    /* mono silence blocks after the last one: the DSP holds about 4 */
#define PCMA_FLAGS    0x0400u

/* audiod's output thread drives the stream; power_off() stops it from another thread, so every
 * call that changes the stream holds lock, and after dsp_pcm_shutdown() no stream starts. */
static struct {
	hal_mutex_t lock;
	bool lock_ready;
	bool shut;
	bool running;          /* configured, until stopped */
	volatile bool started; /* the DSP is asking for blocks */
	volatile bool draining;
	struct dsp_pcm_config config;
	size_t len;
	int16_t buf[RING][BLOCK_MAX];
	volatile bool full[RING];
	unsigned int fill, fill_pos, play;
	bool have_slot;
	bool primed; /* the first block is in the shared buffer */
	hal_sem_t free;
	hal_sem_t tail;
	volatile unsigned int tail_blocks;
	unsigned int tail_target; /* TAIL_BLOCKS, twice in stereo: a stereo block is half as long */
	volatile struct dsp_pcm_stats stats;
} pcm;

static void block_request(int irq, void *arg) {
	(void)irq;
	(void)arg;
	if (dsp_midi_request())
		return;
	pcm.stats.requests++;
	if (!pcm.started)
		return;
	if (pcm.full[pcm.play]) {
		hal_dsp_shared_write(DSP_PCM_BUFFER, (const uint16_t *)pcm.buf[pcm.play], pcm.len);
		pcm.full[pcm.play] = false;
		pcm.play = (pcm.play + 1) % RING;
		pcm.stats.blocks++;
		hal_sem_post(&pcm.free);
	} else {
		hal_dsp_shared_fill(DSP_PCM_BUFFER, 0, pcm.len);
		if (pcm.draining) {
			pcm.stats.silence++;
			if (++pcm.tail_blocks == pcm.tail_target)
				hal_sem_post(&pcm.tail);
		} else {
			pcm.stats.underruns++;
		}
	}
	hal_dsp_flags_set(DSP_PCM_FLAG);
}

int dsp_pcm_init(void) {
	if (!pcm.lock_ready) {
		hal_mutex_init(&pcm.lock);
		pcm.lock_ready = true;
	}
	hal_sem_init(&pcm.free, RING);
	hal_sem_init(&pcm.tail, 0);
	return hal_dsp_irq_attach(DSP_PCM_IRQ_LINE, block_request, NULL);
}

void dsp_pcm_stats(struct dsp_pcm_stats *stats) {
	hal_irqstate_t state = hal_irq_save();

	memcpy(stats, (const void *)&pcm.stats, sizeof(*stats));
	hal_irq_restore(state);
}

bool dsp_pcm_running(void) {
	return pcm.running;
}

unsigned int dsp_pcm_step(void) {
	return pcm.running ? pcm.config.volume : 0;
}

size_t dsp_pcm_block_words(void) {
	return pcm.running ? pcm.len : 0;
}

int dsp_audio_command(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n) {
	int ret = dsp_command(pipe, id, params, n);

	if (ret < 0)
		hal_log(HAL_LOG_ERR, "dsp: command %u on pipe %u failed (%d)", id, pipe, ret);
	return ret;
}

/* The player's rates: the DSP's three I2S clock families (doc/hw/dsp-audio-el71.md fact 3). */
static bool player_rate(unsigned int rate) {
	return rate == 32000 || rate == 44100 || rate == 48000;
}

static int configure(void) {
	const struct dsp_pcm_config *c = &pcm.config;
	const struct audio_route_config route = {c->output, c->rate, c->channels, c->volume};

	return audio_route_open(AUDIO_ROUTE_PCM, &route);
}

/*
 * The stop (doc/hw/dsp-audio-el71.md facts 11 and 13): the player's own DCONF_PCMA with the block
 * length (doc/hw/audio-scripts.md fact 27), then the script's "off" back to the voiceband idle
 * state.
 */
static int stop_sequence(void) {
	const uint16_t off[] = {(uint16_t)pcm.len, HAL_DSP_SHARED_DSP + DSP_PCM_BUFFER, 0, PCMA_FLAGS};
	int ret = dsp_audio_command(DSP_PIPE_PCM, DSP_CMD_DCONF_PCMA, off, 4);
	int r = audio_route_close(AUDIO_ROUTE_PCM);

	return ret < 0 ? ret : r;
}

static int start_locked(const struct dsp_pcm_config *config) {
	struct dsp_info info;
	int ret;

	dsp_get_info(&info);
	if (info.state < 0)
		return info.state;
	if (pcm.running || dsp_midi_running())
		return -EBUSY;
	if ((config->channels != 1 && config->channels != 2) || !player_rate(config->rate) ||
	        config->volume < AUDIO_VOLUME_MUTE || config->volume > AUDIO_VOLUME_STEPS ||
	        (config->output != AUDIO_SPEAKER && config->output != AUDIO_HEADSET))
		return -EINVAL;
	if ((ret = dsp_power_hold()) < 0)
		return ret;

	pcm.config = *config;
	pcm.len = BLOCK_MAX;
	pcm.started = false;
	pcm.primed = false;
	pcm.draining = false;
	memset((void *)pcm.full, 0, sizeof(pcm.full));
	pcm.fill = pcm.play = 0;
	pcm.fill_pos = 0;
	pcm.have_slot = false;
	pcm.tail_blocks = 0;
	pcm.tail_target = TAIL_BLOCKS * config->channels;
	hal_sem_destroy(&pcm.free);
	hal_sem_destroy(&pcm.tail);
	hal_sem_init(&pcm.free, RING);
	hal_sem_init(&pcm.tail, 0);
	pcm.running = true;
	if ((ret = configure()) < 0) {
		/* A direct PCM request during a handset call was refused before opening.
		 * Do not send DCONF_PCMA stop into the call. Roll back a partial open. */
		struct audio_route_info route;

		audio_route_info(&route);
		if (route.users & (1u << AUDIO_ROUTE_PCM))
			stop_sequence();
		pcm.running = false;
		dsp_power_release();
	}
	return ret;
}

static int start_player(void) {
	const uint16_t start[] = {
	        (uint16_t)pcm.len, HAL_DSP_SHARED_DSP + DSP_PCM_BUFFER, (uint16_t)pcm.len, PCMA_FLAGS};

	pcm.started = true;
	int ret = dsp_audio_command(DSP_PIPE_PCM, DSP_CMD_DCONF_PCMA, start, 4);
	if (ret < 0)
		pcm.started = false;
	return ret;
}

/* The first block goes straight into the shared buffer, as the stock player does. */
static int commit(void) {
	unsigned int i = pcm.fill;

	pcm.fill = (pcm.fill + 1) % RING;
	pcm.fill_pos = 0;
	pcm.have_slot = false;
	if (!pcm.primed) {
		hal_dsp_shared_write(DSP_PCM_BUFFER, (const uint16_t *)pcm.buf[i], pcm.len);
		pcm.play = pcm.fill;
		pcm.stats.blocks++;
		hal_dsp_flags_set(DSP_PCM_FLAG);
		pcm.primed = true;
		hal_sem_post(&pcm.free);
		return 0;
	}
	pcm.full[i] = true;
	if (!pcm.started && pcm.fill == pcm.play)
		return start_player();
	return 0;
}

static int write_locked(const int16_t *samples, size_t n) {
	if (!pcm.running)
		return -EINVAL;
	audio_route_poll();
	while (n) {
		if (!pcm.have_slot) {
			if (!hal_sem_timedwait(&pcm.free, WRITE_TIMEOUT))
				return -ETIMEDOUT;
			pcm.have_slot = true;
		}
		size_t k = pcm.len - pcm.fill_pos;
		int ret;

		if (k > n)
			k = n;
		memcpy(&pcm.buf[pcm.fill][pcm.fill_pos], samples, k * sizeof(*samples));
		pcm.fill_pos += k;
		samples += k;
		n -= k;
		if (pcm.fill_pos == pcm.len && (ret = commit()) < 0)
			return ret;
	}
	return 0;
}

static int volume_locked(unsigned int step) {
	if (step < AUDIO_VOLUME_MUTE || step > AUDIO_VOLUME_STEPS)
		return -EINVAL;
	if (!pcm.running)
		return -EINVAL;
	pcm.config.volume = step;
	return audio_route_volume(AUDIO_ROUTE_PCM, step);
}

static int stop_locked(void) {
	int ret;

	if (!pcm.running)
		return 0;
	if (pcm.fill_pos > 0) {
		memset(&pcm.buf[pcm.fill][pcm.fill_pos], 0,
		        (pcm.len - pcm.fill_pos) * sizeof(pcm.buf[0][0]));
		pcm.fill_pos = pcm.len;
		commit();
	}
	if (pcm.primed && !pcm.started)
		start_player();
	if (pcm.started) {
		pcm.draining = true;
		if (!hal_sem_timedwait(&pcm.tail, WRITE_TIMEOUT))
			hal_log(HAL_LOG_WARN, "dsp: no block requests while draining");
	}
	pcm.started = false;
	ret = stop_sequence();
	pcm.running = false;
	dsp_power_release();
	return ret;
}

/* Without dsp_pcm_init() the DSP refused its stream or never booted: report its state. */
static int not_initialized(void) {
	struct dsp_info info;

	dsp_get_info(&info);
	return info.state < 0 ? info.state : -ENODEV;
}

#define LOCKED(call)                  \
	do {                              \
		if (!pcm.lock_ready)          \
			return not_initialized(); \
		hal_mutex_lock(&pcm.lock);    \
		int ret_ = (call);            \
		hal_mutex_unlock(&pcm.lock);  \
		return ret_;                  \
	} while (0)

int dsp_pcm_start(const struct dsp_pcm_config *config) {
	LOCKED(pcm.shut ? -ESHUTDOWN : start_locked(config));
}

int dsp_pcm_write(const int16_t *samples, size_t n) {
	LOCKED(write_locked(samples, n));
}

int dsp_pcm_volume(unsigned int step) {
	LOCKED(volume_locked(step));
}

int dsp_pcm_stop(void) {
	LOCKED(stop_locked());
}

int dsp_pcm_shutdown(void) {
	if (!pcm.lock_ready)
		return 0;
	hal_mutex_lock(&pcm.lock);
	pcm.shut = true;
	int ret = stop_locked();
	int midi_ret = dsp_midi_shutdown();

	if (!ret && midi_ret != -ENODEV)
		ret = midi_ret;
	hal_mutex_unlock(&pcm.lock);
	return ret;
}
