/* SPDX-License-Identifier: MIT */
/*
 * PCM output through the stock player (doc/hw/dsp-audio-el71.md "Sequence", facts 1-13, 31
 * and 42-50): mono or stereo (interleaved, left first), 640 words per block at every rate; one
 * shared buffer at D:D6DB that the DSP asks to be refilled with an interrupt, answered
 * by writing a whole block and setting flag 8. A ring of ARM-side buffers sits in front of it, so
 * the writer fills while the interrupt hands blocks over; it is as deep as the stream asks for
 * (doc/hw/stock-playback.md: the stock's interrupt has 232 to 464 ms), and what the interrupt
 * hasn't handed over can be taken back. The player starts once the shared buffer and START_BLOCKS
 * of the ring are full, because the DSP asks for several blocks about 1 ms apart right after the
 * start. Missing blocks are answered with silence, because the DSP would replay the
 * old buffer otherwise. The DSP's graph and the PMIC's path come from the stock script's requests
 * (routing.c, D85); the player adds only its buffer commands.
 *
 * Direct output (doc/mp3-dsp.md "Direct output", D108): MP3 jobs append their PCM to a FIFO in
 * the DSP's XRAM, and a request makes the DSP's worker fill the buffer itself: the interrupt
 * posts how many FIFO words to take, the worker answers with INT_TOMCU3, and that sets flag 8.
 * The ARM keeps the FIFO's level from finished jobs and answered requests. A request that finds
 * less than a block waits for a job that is running, else takes what there is and silence.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <platform/audio_route.h>
#include <platform/dsp.h>

#include "dsp_internal.h"
#include "dsp_mp3_code.h"

#define BLOCK_MAX     640u
#define RING          DSP_PCM_DEPTH_MAX
#define START_BLOCKS  4u
#define KEEP_BLOCKS   2u    /* never taken back: the interrupt may be about to need them */
#define WRITE_TIMEOUT 1000u /* ms without a block request before the writer gives up */
#define CHECK_TIMEOUT 100u  /* ms without one before the writer asks whether the DSP still runs */
#define PROGRESS      64u   /* blocks that make a set-up a success: the next one is worth a try */
#define TAIL_BLOCKS   6u    /* mono silence blocks after the last one: the DSP holds about 4 */
#define PCMA_FLAGS    0x0400u
#define DIRECT_REQ    (FW89_DSP_MP3_CORE_REQ - HAL_DSP_SHARED_DSP)
#define DIRECT_TAKE   (FW89_DSP_MP3_CORE_TAKE - HAL_DSP_SHARED_DSP)
#define DIRECT_ACK    (FW89_DSP_MP3_CORE_ACK - HAL_DSP_SHARED_DSP)
#define DIRECT_GAIN   (FW89_DSP_MP3_CORE_GAIN - HAL_DSP_SHARED_DSP)
#define FIFO_WORDS    FW89_DSP_MP3_CORE_FIFO_WORDS
/* The most frames one granule appends: an MP3 granule (an AAC frame plays in halves of 512), and
 * the frames of the job's output a granule may start in. */
#define GRANULE       576u
#define AAC_FRAME     1024u

_Static_assert(DIRECT_TAKE == DIRECT_REQ + 1 && DIRECT_ACK == DIRECT_REQ + 2 &&
                       DIRECT_GAIN == DIRECT_REQ + 3 && DIRECT_REQ >= 0x560u &&
                       DIRECT_GAIN <= 0x569u,
        "direct output's shared words in 0x560-0x569 (doc/hw/dsp-memory-map.md fact 36)");
_Static_assert(FIFO_WORDS >= 2u * GRANULE + BLOCK_MAX, "a granule fits beside a block");

/* audiod's output thread drives the stream; power_off() stops it from another thread, so every
 * call that changes the stream holds lock, and after dsp_pcm_shutdown() no stream starts. */
static struct {
	hal_mutex_t lock;
	bool lock_ready;
	bool shut;
	volatile bool wireless;
	unsigned sbc_cookie;
	uint32_t epoch;
	bool running;          /* configured, until stopped */
	volatile bool started; /* the DSP is asking for blocks */
	volatile bool draining;
	struct dsp_pcm_config config;
	size_t len;
	unsigned int depth; /* blocks of the ring in use */
	bool filled;        /* the ring has been full: stats.low counts from there */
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
	/* Direct output. */
	bool direct;
	unsigned int direct_ch;
	unsigned int need;            /* FIFO words per block */
	unsigned int unsent;          /* a headset's: FIFO words of the granules before */
	volatile unsigned int level;  /* FIFO words, after the last finished job and answer */
	volatile unsigned int asked;  /* words the request being answered takes, + 1; 0: none */
	volatile bool inflight;       /* a job runs: a short request waits for it */
	volatile bool deferred;
	uint16_t req;
	uint64_t asked_at;
	hal_sem_t answered;
	/* dsp_pcm_direct_end(): the FIFO plays out, then the ring, whose first block starts at word
	 * ho_rem, after the FIFO's last ho_rem words (ho_tail: that block is being asked for). */
	volatile bool handover, ho_tail;
	unsigned int ho_rem;
	uint32_t restarts; /* dsp_restart_count() when the player was set up */
	volatile uint32_t request_us; /* the last block request */
	uint32_t relaunched_at; /* stats.blocks at the last set-up under way */
} pcm;

/* The graph needs setting up again (D123). */
static bool lost(void) {
	return pcm.running && pcm.restarts != dsp_restart_count();
}

static void direct_request(void);

/* Blocks the interrupt hasn't handed over. */
static unsigned int queued(void) {
	unsigned int n = 0;

	while (n < RING && pcm.full[(pcm.play + n) % RING])
		n++;
	return n;
}

static void ring_request(void) {
	if (pcm.filled && !pcm.draining) {
		unsigned int n = queued();

		if (n < pcm.stats.low)
			pcm.stats.low = n;
	}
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

static void block_request(int irq, void *arg) {
	(void)irq;
	(void)arg;
	if (dsp_midi_request())
		return;
	pcm.stats.requests++;
	pcm.request_us = hal_stm_us();
	if (!pcm.started || pcm.restarts != dsp_restart_count())
		return;
	/* As the stock player: while the DSP hasn't taken the last block, the request is left. */
	if (hal_dsp_flags() & DSP_PCM_FLAG) {
		pcm.stats.pending++;
		return;
	}
	if (pcm.direct)
		direct_request();
	else
		ring_request();
}

/* Interrupts off, or in the interrupt. */
static void direct_issue(unsigned int take) {
	uint16_t w = (uint16_t)take;

	pcm.asked = take + 1;
	pcm.asked_at = hal_time_us();
	hal_dsp_shared_write(DIRECT_TAKE, &w, 1);
	w = ++pcm.req;
	hal_dsp_shared_write(DIRECT_REQ, &w, 1);
}

static void direct_request(void) {
	if (pcm.asked || (pcm.level < pcm.need && pcm.inflight)) {
		pcm.deferred = true;
		return;
	}
	pcm.deferred = false;
	if (pcm.level >= pcm.need) {
		direct_issue(pcm.need);
		pcm.stats.direct++;
		return;
	}
	if (pcm.handover && !pcm.level) {
		memset(pcm.buf[pcm.play], 0, pcm.ho_rem * sizeof(pcm.buf[0][0]));
		pcm.direct = pcm.handover = false;
		ring_request();
		return;
	}
	if (pcm.handover && pcm.full[pcm.play]) {
		pcm.ho_tail = true;
		pcm.stats.direct++;
		direct_issue(pcm.level);
		return;
	}
	if (pcm.draining) {
		pcm.stats.silence++;
		if (!pcm.level && ++pcm.tail_blocks == pcm.tail_target)
			hal_sem_post(&pcm.tail);
	} else {
		pcm.stats.underruns++;
	}
	direct_issue(pcm.level);
}

static void direct_answered(int irq, void *arg) {
	uint16_t ack;

	(void)irq;
	(void)arg;
	if (dsp_mic_request())
		return;
	hal_dsp_shared_read(DIRECT_ACK, &ack, 1);
	if (!pcm.asked || ack != pcm.req)
		return;
	pcm.level -= pcm.asked - 1;
	pcm.asked = 0;
	uint32_t us = (uint32_t)(hal_time_us() - pcm.asked_at);
	if (us > pcm.stats.direct_max_us)
		pcm.stats.direct_max_us = us;
	if (pcm.wireless) {
		hal_sem_post(&pcm.answered);
		return;
	}
	if (pcm.ho_tail) {
		/* The FIFO's last words, then the ring's first block from where they end. */
		unsigned int at = pcm.ho_rem;

		hal_dsp_shared_write(DSP_PCM_BUFFER + at, (const uint16_t *)pcm.buf[pcm.play] + at,
		        pcm.len - at);
		pcm.full[pcm.play] = false;
		pcm.play = (pcm.play + 1) % RING;
		pcm.stats.blocks++;
		hal_sem_post(&pcm.free);
		pcm.ho_tail = pcm.handover = pcm.direct = false;
	}
	hal_dsp_flags_set(DSP_PCM_FLAG);
	hal_sem_post(&pcm.answered);
	/* A request that came while this answer was pending finds flag 8 set now: the stock leaves
	 * such a request, and answering it would overwrite the block the DSP hasn't taken. */
	if (pcm.deferred) {
		pcm.deferred = false;
		pcm.stats.pending++;
	}
}

bool dsp_pcm_direct_active(void) {
	return pcm.direct || pcm.wireless;
}

int dsp_pcm_init(void) {
	if (!pcm.lock_ready) {
		hal_mutex_init(&pcm.lock);
		pcm.lock_ready = true;
	}
	hal_sem_init(&pcm.free, START_BLOCKS);
	hal_sem_init(&pcm.tail, 0);
	hal_sem_init(&pcm.answered, 0);
	pcm.stats.low = UINT32_MAX;
	int ret = hal_dsp_irq_attach(DSP_DIRECT_IRQ_LINE, direct_answered, NULL);
	if (ret < 0)
		return ret;
	return hal_dsp_irq_attach(DSP_PCM_IRQ_LINE, block_request, NULL);
}

void dsp_pcm_stats(struct dsp_pcm_stats *stats) {
	hal_irqstate_t state = hal_irq_save();

	memcpy(stats, (const void *)&pcm.stats, sizeof(*stats));
	hal_irq_restore(state);
}

void dsp_pcm_low_reset(void) {
	pcm.stats.low = UINT32_MAX;
}

bool dsp_pcm_running(void) {
	return pcm.running || pcm.wireless;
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

/* The player's rates: the DSP's three I2S clock families (doc/hw/dsp-audio-el71.md fact 3), and
 * 16 to 24 kHz, which the stock's rate profiles convert on the DSP (facts 5 and 52). */
static bool player_rate(unsigned int rate) {
	return rate == 16000 || rate == 22050 || rate == 24000 || rate == 32000 || rate == 44100 ||
	       rate == 48000;
}

static int configure(void) {
	const struct dsp_pcm_config *c = &pcm.config;
	const struct audio_route_config route = {
	        .output = c->output, .rate = c->rate, .channels = c->channels, .step = c->volume};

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

static void ring_reset(void) {
	pcm.started = false;
	pcm.primed = false;
	pcm.draining = false;
	pcm.filled = false;
	memset((void *)pcm.full, 0, sizeof(pcm.full));
	pcm.fill = pcm.play = 0;
	pcm.fill_pos = 0;
	pcm.have_slot = false;
	pcm.tail_blocks = 0;
	pcm.direct = false;
	pcm.handover = pcm.ho_tail = false;
	pcm.level = pcm.asked = 0;
	pcm.inflight = pcm.deferred = false;
	pcm.restarts = dsp_restart_count();
	hal_sem_destroy(&pcm.free);
	hal_sem_destroy(&pcm.tail);
	hal_sem_init(&pcm.free, pcm.depth);
	hal_sem_init(&pcm.tail, 0);
}

/*
 * After a restart the player starts over as at its start: the route opened again (the DSP's graph
 * went with it), the ring empty, so the writer's next blocks prime and start it. Direct output's
 * FIFO went too: -EIO, and audiod goes on through the ring (doc/mp3-dsp.md). The same for a DSP
 * that runs but has stopped asking for blocks.
 */
static int relaunch_locked(void) {
	bool restarted = lost();

	if (pcm.direct)
		return -EIO;
	if (pcm.started) {
		uint32_t us = hal_stm_us() - pcm.request_us;
		uint32_t block_us = pcm.len / pcm.config.channels * 1000000u / pcm.config.rate;

		hal_log(HAL_LOG_WARN, "dsp: no sound for %lu ms, %s", (unsigned long)(us / 1000),
		        restarted ? "the DSP was restarted" : "the DSP runs");
		pcm.stats.underruns += us / block_us;
	}
	if (restarted)
		audio_route_close(AUDIO_ROUTE_PCM);
	else
		stop_sequence();
	ring_reset();
	pcm.relaunched_at = pcm.stats.blocks;
	int ret = configure();
	hal_log(HAL_LOG_WARN, "dsp: PCM player set up again (%d)", ret);
	return ret;
}

/* Without a block request a hung DSP is restarted (D123), and a player that has stopped set up again. */
static int wait_slot(void) {
	for (unsigned int ms = 0; !hal_sem_timedwait(&pcm.free, CHECK_TIMEOUT);) {
		ms += CHECK_TIMEOUT;
		if (pcm.started && !lost() && dsp_check() < 0)
			return -ETIMEDOUT;
		if (!lost()) {
			if (ms < WRITE_TIMEOUT)
				continue;
			if (!pcm.started || pcm.stats.blocks - pcm.relaunched_at < PROGRESS)
				return -ETIMEDOUT;
		}
		if (relaunch_locked() < 0)
			return -ETIMEDOUT;
	}
	pcm.have_slot = true;
	return 0;
}

static int start_locked(const struct dsp_pcm_config *config) {
	struct dsp_info info;
	int ret;

	dsp_get_info(&info);
	if (info.state < 0)
		return info.state;
	if (pcm.running || pcm.wireless || dsp_midi_running())
		return -EBUSY;
	if ((config->channels != 1 && config->channels != 2) || !player_rate(config->rate) ||
	        config->volume < AUDIO_VOLUME_MUTE || config->volume > AUDIO_VOLUME_STEPS ||
	        (config->output != AUDIO_SPEAKER && config->output != AUDIO_HEADSET))
		return -EINVAL;
	if ((ret = dsp_power_hold()) < 0)
		return ret;

	pcm.config = *config;
	pcm.len = BLOCK_MAX;
	pcm.depth = config->depth < START_BLOCKS ? START_BLOCKS :
	            config->depth > RING ? RING : config->depth;
	pcm.tail_target = TAIL_BLOCKS * config->channels;
	ring_reset();
	pcm.relaunched_at = pcm.stats.blocks - PROGRESS;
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
	pcm.request_us = hal_stm_us();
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
	unsigned int n = queued();

	if (n + 1 >= pcm.depth)
		pcm.filled = true;
	if (!pcm.started && n >= START_BLOCKS)
		return start_player();
	return 0;
}

static int write_locked(const int16_t *samples, size_t n) {
	int ret;

	if (!pcm.running || (pcm.direct && !pcm.handover))
		return -EINVAL;
	if (lost() && (ret = relaunch_locked()) < 0)
		return ret;
	audio_route_poll();
	while (n) {
		if (!pcm.have_slot && (ret = wait_slot()) < 0)
			return ret;
		size_t k = pcm.len - pcm.fill_pos;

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

/* What direct output left in the DSP's FIFO comes first and isn't the ring's. */
static size_t take_back_locked(size_t max) {
	size_t got = 0;

	if (!pcm.running || !pcm.started || pcm.direct || pcm.handover || lost())
		return 0;
	if (pcm.fill_pos > max)
		return 0;
	got = pcm.fill_pos;
	pcm.fill_pos = 0;
	hal_irqstate_t st = hal_irq_save();
	for (unsigned int n = queued(); n > KEEP_BLOCKS && got + pcm.len <= max; n--) {
		pcm.fill = (pcm.fill + RING - 1) % RING;
		pcm.full[pcm.fill] = false;
		pcm.stats.taken++;
		got += pcm.len;
		hal_sem_post(&pcm.free);
	}
	if (got)
		pcm.filled = false;
	hal_irq_restore(st);
	return got;
}

static int volume_locked(unsigned int step) {
	if (step < AUDIO_VOLUME_MUTE || step > AUDIO_VOLUME_STEPS)
		return -EINVAL;
	if (!pcm.running)
		return -EINVAL;
	pcm.config.volume = step;
	return audio_route_volume(AUDIO_ROUTE_PCM, step);
}

static uint16_t q14(uint16_t gain) {
	return gain >= 32768u ? 0x4000u : (uint16_t)(gain >> 1);
}

static int direct_begin(unsigned int channels, uint16_t g) {
	int ret = dsp_synth_direct_begin(channels, g);
	if (ret < 0)
		return ret;
	pcm.stats.direct_gain = g;
	/* REQ and ACK are live. Resetting them in separate writes can make
	 * the worker see a phantom request during a track or EQ change. */
	hal_dsp_shared_set(FW89_DSP_MP3_CORE_EQ_COUNT - HAL_DSP_SHARED_DSP, 0);
	hal_dsp_shared_write(DIRECT_GAIN, &g, 1);
	pcm.req = hal_dsp_shared_get(DIRECT_ACK);
	pcm.direct_ch = channels;
	pcm.need = pcm.len / 2 * channels;
	hal_sem_destroy(&pcm.answered);
	hal_sem_init(&pcm.answered, 0);
	return 0;
}

static int direct_start_locked(unsigned int channels, uint16_t gain) {
	if (!pcm.running || pcm.direct || pcm.primed || pcm.fill_pos || pcm.have_slot ||
	        (channels != 1 && channels != 2))
		return -EINVAL;
	int ret = direct_begin(channels, q14(gain));
	if (ret < 0)
		return ret;
	pcm.direct = true;
	return 0;
}

static int direct_end_locked(void) {
	hal_irqstate_t st = hal_irq_save();
	int ret = 0;

	if (!pcm.running || pcm.handover || !pcm.direct) {
		ret = -EINVAL;
	} else if (!pcm.started) {
		ret = -EBUSY;
	} else {
		pcm.ho_rem = pcm.level % pcm.need;
		pcm.fill_pos = pcm.ho_rem;
		pcm.have_slot = false;
		pcm.handover = true;
	}
	hal_irq_restore(st);
	return ret;
}


/* Waits for the request out to be answered. */
static int direct_wait(void) {
	while (pcm.asked)
		if (!hal_sem_timedwait(&pcm.answered, WRITE_TIMEOUT))
			return -ETIMEDOUT;
	return 0;
}

/* The first block, before the player starts: no audio interrupt wakes the DSP yet, a command does. */
static int direct_prime(void) {
	hal_irqstate_t st = hal_irq_save();
	unsigned int take = pcm.level < pcm.need ? pcm.level : pcm.need;

	direct_issue(take);
	pcm.stats.direct++;
	hal_irq_restore(st);
	int ret = dsp_synth_direct_poke();
	if (ret < 0)
		return ret;
	if ((ret = direct_wait()) < 0)
		return ret;
	pcm.primed = true;
	return 0;
}

static int direct_granule_locked(const struct dsp_direct_granule *g, unsigned *cookie) {
	unsigned int output = g->codec == DSP_SYNTH_AAC ? AAC_FRAME : GRANULE;
	if (!pcm.running || !pcm.direct || pcm.handover || g->frames > GRANULE ||
	        g->head + g->frames > output)
		return -EINVAL;
	if (lost())
		return -EIO;
	unsigned int count = g->frames * pcm.direct_ch;
	int ret;

	if (!g->job && !count)
		return 0;
	audio_route_poll();
	while (FIFO_WORDS - pcm.level < count) {
		if (!pcm.started) {
			if ((ret = start_player()) < 0)
				return ret;
			continue;
		}
		if (!hal_sem_timedwait(&pcm.answered, WRITE_TIMEOUT))
			return -ETIMEDOUT;
	}
	hal_irqstate_t st = hal_irq_save();
	pcm.inflight = true;
	hal_irq_restore(st);
	ret = g->flac ? dsp_synth_flac_append(g->head * pcm.direct_ch, count) :
	        dsp_synth_direct_job(g->codec, g->job, g->words, g->head * pcm.direct_ch, count,
	                g->again, cookie);
	st = hal_irq_save();
	pcm.inflight = false;
	if (!ret)
		pcm.level += count;
	if (pcm.deferred && !pcm.asked)
		direct_request();
	hal_irq_restore(st);
	if (ret < 0)
		return ret;
	if (!pcm.primed && pcm.level >= pcm.need && (ret = direct_prime()) < 0)
		return ret;
	if (pcm.primed && !pcm.started && FIFO_WORDS - pcm.level < GRANULE * pcm.direct_ch)
		return start_player();
	return 0;
}

static int direct_gain_locked(uint16_t gain) {
	uint16_t g = q14(gain);

	if (!pcm.wireless && (!pcm.running || !pcm.direct || pcm.handover))
		return -EINVAL;
	hal_dsp_shared_write(DIRECT_GAIN, &g, 1);
	pcm.stats.direct_gain = g;
	return 0;
}

/* Drive the synthesis FIFO without opening the speaker graph. Only
 * subbands cross back to the ARM. Never wait on the Bluetooth thread. */
static bool bt_valid(void) {
	bool claimed;
	return pcm.restarts == dsp_restart_count() && pcm.epoch == dsp_xram_epoch(&claimed) &&
	       !claimed;
}

static int bt_start_locked(unsigned channels, uint16_t gain) {
	if (pcm.shut || pcm.running || pcm.wireless || dsp_midi_running())
		return -EBUSY;
	if ((channels != 1 && channels != 2) || !dsp_pcm_direct_ready())
		return -ENOTSUP;
	int ret = dsp_power_hold();
	if (ret < 0)
		return ret;
	bool claimed;
	pcm.epoch = dsp_xram_epoch(&claimed);
	pcm.restarts = dsp_restart_count();
	ret = claimed ? -ENOTSUP : direct_begin(channels, q14(gain));
	if (ret < 0) {
		dsp_power_release();
		return ret;
	}
	pcm.level = pcm.unsent = pcm.asked = pcm.sbc_cookie = 0;
	pcm.wireless = true;
	return 0;
}

static int bt_request(void *take) {
	/* dsp_sbc_block() may have restarted the DSP. */
	if (!bt_valid())
		return -ENOTSUP;
	hal_irqstate_t st = hal_irq_save();
	direct_issue(*(unsigned *)take);
	hal_irq_restore(st);
	int ret = dsp_synth_direct_poke_held();
	return ret < 0 ? ret : direct_wait();
}

static int bt_drain(int16_t *bands, bool finish) {
	unsigned frame = 128 * pcm.direct_ch;
	int words = 0;
	while (pcm.level >= frame || (finish && pcm.level)) {
		if (!bt_valid())
			return -ENOTSUP;
		unsigned take = pcm.level >= 2 * frame ? 2 * frame :
		                pcm.level >= frame ? frame : pcm.level;
		unsigned frames = take > frame ? 2 : 1;
		int ret = dsp_sbc_block(frames, bt_request, &take, bands + words, &pcm.sbc_cookie);
		if (ret < 0)
			return ret;
		words += 256 * frames;
	}
	return words;
}

static int bt_granule_locked(const struct dsp_direct_granule *g, unsigned *cookie, int16_t *bands) {
	unsigned output = g->codec == DSP_SYNTH_AAC ? AAC_FRAME : GRANULE;
	if (!pcm.wireless || !bands || g->frames > GRANULE || g->head > output - g->frames ||
	        pcm.level >= 128 * pcm.direct_ch || pcm.asked)
		return -EINVAL;
	if (!bt_valid())
		return -ENOTSUP;
	unsigned count = g->frames * pcm.direct_ch;
	pcm.unsent = pcm.level;
	if (!g->job && !count)
		return 0;
	int ret = g->flac ? dsp_synth_flac_append(g->head * pcm.direct_ch, count) :
	        dsp_synth_direct_job(g->codec, g->job, g->words, g->head * pcm.direct_ch, count,
	                g->again, cookie);
	if (ret < 0)
		return ret;
	pcm.level += count;
	int words = bt_drain(bands, false);
	if (words >= 0)
		pcm.unsent = pcm.level;
	return words;
}

static int bt_stop_locked(int16_t *bands) {
	if (!pcm.wireless)
		return 0;
	int ret = bands && !pcm.asked && pcm.level < 128 * pcm.direct_ch ? bt_drain(bands, true) : 0;
	hal_irqstate_t st = hal_irq_save();
	pcm.asked = pcm.level = 0;
	pcm.wireless = false;
	hal_irq_restore(st);
	dsp_power_release();
	return ret;
}

static int stop_locked(void) {
	if (pcm.wireless)
		return bt_stop_locked(NULL);
	int ret;

	if (!pcm.running)
		return 0;
	if (lost()) {
		/* Nothing of the old stream is left to play out. */
		pcm.started = pcm.primed = false;
		pcm.direct = pcm.handover = false;
		pcm.fill_pos = 0;
	}
	if (pcm.direct && !pcm.primed && pcm.level)
		direct_prime();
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
	pcm.direct = pcm.handover = pcm.ho_tail = false;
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

/*
 * IDLE only wakes a DSP that nothing holds: the stock leaves it out while a player is on
 * (doc/hw/dsp-boot.md fact 31). Sent to a running graph, it can end the PCM requests for good,
 * and closing the route around it loses what the DSP has taken. After a restart there is no graph,
 * and the lock keeps the player from setting it up meanwhile.
 */
int dsp_l1_command(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n) {
	if (pipe != DSP_PIPE_RESERVED || id != DSP_CMD_IDLE || !pcm.lock_ready)
		return dsp_command(pipe, id, params, n);

	hal_mutex_lock(&pcm.lock);
	bool gone = (pcm.running || pcm.wireless) && pcm.restarts != dsp_restart_count();
	bool held = !dsp_l1_alone() && !gone;
	int ret = held ? 0 : dsp_command(pipe, id, params, n);
	hal_mutex_unlock(&pcm.lock);
	return ret;
}

size_t dsp_pcm_queued(void) {
	hal_irqstate_t st = hal_irq_save();
	size_t n = pcm.running && !pcm.direct ? queued() * pcm.len : 0;

	hal_irq_restore(st);
	return n;
}

size_t dsp_pcm_take_back(size_t max) {
	if (!pcm.lock_ready)
		return 0;
	hal_mutex_lock(&pcm.lock);
	size_t n = take_back_locked(max);
	hal_mutex_unlock(&pcm.lock);
	return n;
}

int dsp_pcm_start(const struct dsp_pcm_config *config) {
	LOCKED(pcm.shut ? -ESHUTDOWN : start_locked(config));
}

int dsp_pcm_write(const int16_t *samples, size_t n) {
	LOCKED(write_locked(samples, n));
}

int dsp_pcm_volume(unsigned int step) {
	LOCKED(volume_locked(step));
}

int dsp_pcm_direct_eq(const int16_t *taps, unsigned bands) {
	LOCKED(pcm.direct && !pcm.primed && !pcm.level && pcm.len == 640 ?
	        dsp_synth_eq(taps, bands) : -ENOTSUP);
}

int dsp_pcm_direct_start(unsigned int channels, uint16_t gain) {
	LOCKED(direct_start_locked(channels, gain));
}

int dsp_pcm_direct_granule(const struct dsp_direct_granule *g, unsigned *cookie) {
	LOCKED(direct_granule_locked(g, cookie));
}

bool dsp_pcm_direct_ready(void) {
	return dsp_synth_direct_ready(DSP_SYNTHS);
}

int dsp_pcm_direct_end(void) {
	LOCKED(direct_end_locked());
}

int dsp_pcm_direct_gain(uint16_t gain) {
	LOCKED(direct_gain_locked(gain));
}

int dsp_pcm_stop(void) {
	LOCKED(stop_locked());
}

int dsp_pcm_bt_start(unsigned channels, uint16_t gain) {
	LOCKED(bt_start_locked(channels, gain));
}

int dsp_pcm_bt_granule(const struct dsp_direct_granule *g, unsigned *cookie, int16_t *bands) {
	LOCKED(bt_granule_locked(g, cookie, bands));
}

size_t dsp_pcm_bt_left(void) {
	if (!pcm.lock_ready)
		return 0;
	hal_mutex_lock(&pcm.lock);
	size_t frames = pcm.wireless ? pcm.unsent / pcm.direct_ch : 0;

	pcm.unsent = pcm.level = 0;
	hal_mutex_unlock(&pcm.lock);
	return frames;
}

int dsp_pcm_bt_stop(int16_t *bands) {
	LOCKED(bt_stop_locked(bands));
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
