/* SPDX-License-Identifier: MIT */
/*
 * MIDI through the S66 0602 DSP's synth with the Siemens bank, as the stock plays it
 * (doc/hw/sgold-s66-dsp.md "Stock MIDI"): the PCM output set-up for 32 kHz, the wave download
 * (command 33, one chunk per request), four-lane frames answered on the request interrupt with
 * COM flag 10, five voices-off frames and the PCM stop. lib/midi encodes the records
 * (MIDI_BANK_0602). The PCM player and the synth share the request interrupt and the output: one
 * plays at a time (-EBUSY).
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <fw89_audio.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "dsp_internal.h"
#include "sgold_internal.h"

/* 160 ms: a stop plays out what is queued, so a longer ring would be heard after a pause. */
#define RING             8u
#define FRAME            DSP_MIDI_FRAME_WORDS
#define LANE_WORDS       64u
#define LANE_EMPTY       0xC4CCu
#define SHARED_FRAME     0x28Du /* lanes at 0x28D, 0x2CD, 0x30D, 0x34D; also the download's count */
#define SHARED_CHUNK     0x28Eu
#define CHUNK_WORDS      255u
#define CHUNK_FIRST      0x8000u
#define CHUNK_DONE       0xFFFFu
#define MIDI_FLAG        (1u << 10)
#define WRITE_TIMEOUT    1000u /* ms without a request before the writer gives up */
#define CHUNK_SPIN_US    5000u
#define CHUNK_TIMEOUT_US 1000000u
#define OFF_FRAMES       5u
#define GAIN_UNITY       32768u /* Q15 */

/* The SGOLD bank (doc/hw/sgold-s66-dsp.md "Stock MIDI"): the same bytes in every SGOLD stock. */
#define TABLE_WORDS  0xD0Eu
#define WAVE_WORDS   0x1575u

#ifndef FW89_AUDIO_MIDI_TABLE
#error "no MIDI bank: tools/fw89.py bundles it from FW89_FULLFLASH_S66 (D118)"
#else
static_assert(FW89_AUDIO_MIDI_TABLE_SIZE == TABLE_WORDS * 2, "S66 embedded MIDI table size");
static_assert(FW89_AUDIO_MIDI_WAVES_SIZE == WAVE_WORDS * 2, "S66 embedded MIDI wave size");
#endif

static struct {
	hal_mutex_t lock;
	bool ready;
	bool running;
	volatile bool started; /* frames are answered on the interrupt */
	volatile bool downloading;
	volatile unsigned int chunk_requests; /* requests during the download */
	uint16_t ring[RING][FRAME];
	volatile bool full[RING];
	unsigned int fill, play;
	hal_sem_t free;
	hal_sem_t drained;
	volatile unsigned int off_left; /* voices-off frames still to go out */
	volatile unsigned int missed; /* requests that found no frame */
	uint16_t gain;
	enum audio_output output;
	uint32_t restarts; /* dsp_restart_count() at the start */
	int bank_err; /* 1: not looked for yet */
	struct dsp_midi_bank bank;
} midi = {.bank_err = 1, .gain = GAIN_UNITY};

/* --- The bank ------------------------------------------------------------------------------- */

static int find_bank(void) {
	/* Bundled from the owner's fullflash and checked at build time (tools/sgold/audio.py). */
	const uint8_t *table = FW89_AUDIO_MIDI_TABLE;
	const uint8_t *waves = FW89_AUDIO_MIDI_WAVES;

	midi.bank.table = (const uint16_t *)(const void *)table;
	midi.bank.table_words = TABLE_WORDS;
	midi.bank.waves = (const uint16_t *)(const void *)waves;
	midi.bank.wave_words = WAVE_WORDS;
	midi.bank.at = (uintptr_t)table;
	midi.bank.stock = true;
	return 0;
}

static int midi_init(void);

int dsp_midi_bank(struct dsp_midi_bank *bank) {
	midi_init();
	hal_mutex_lock(&midi.lock);
	if (midi.bank_err > 0) {
		midi.bank_err = find_bank();
		if (midi.bank_err == 0)
			hal_log(HAL_LOG_INFO, "dsp: MIDI bank at 0x%08lx (stock SGOLD), %lu + %lu words",
			        (unsigned long)midi.bank.at, (unsigned long)midi.bank.table_words,
			        (unsigned long)midi.bank.wave_words);
		else
			hal_log(HAL_LOG_WARN, "dsp: no MIDI bank (%d)", midi.bank_err);
	}
	int ret = midi.bank_err;

	if (!ret)
		*bank = midi.bank;
	hal_mutex_unlock(&midi.lock);
	return ret;
}

/* --- Frames --------------------------------------------------------------------------------- */

void sgold_midi_request(void) {
	if (midi.downloading) {
		midi.chunk_requests++;
		return;
	}
	if (!midi.started)
		return;
	/* The DSP clears flag 10 once it has taken the frame. */
	if (hal_dsp_flags() & MIDI_FLAG)
		return;
	if (midi.full[midi.play]) {
		hal_dsp_shared_write(SHARED_FRAME, midi.ring[midi.play], FRAME);
		midi.full[midi.play] = false;
		midi.play = (midi.play + 1) % RING;
		hal_sem_post(&midi.free);
		if (midi.off_left && --midi.off_left == 0)
			hal_sem_post(&midi.drained);
	} else {
		midi.missed++;
		for (unsigned int k = 0; k < FRAME / LANE_WORDS; k++)
			hal_dsp_shared_set(SHARED_FRAME + k * LANE_WORDS, LANE_EMPTY);
	}
	hal_dsp_flags_set(MIDI_FLAG);
}

static int queue_frame(const uint16_t *frame) {
	if (midi.restarts != dsp_restart_count())
		return -EIO; /* the synth went with the DSP's restart: audiod starts it again */
	if (!hal_sem_timedwait(&midi.free, WRITE_TIMEOUT)) {
		dsp_check();
		return -ETIMEDOUT;
	}
	memcpy(midi.ring[midi.fill], frame, sizeof(midi.ring[0]));
	midi.full[midi.fill] = true;
	midi.fill = (midi.fill + 1) % RING;
	return 0;
}

/* --- Start and stop -------------------------------------------------------------------------- */

/* The DSP has read the last chunk: a request since `since`, and 0xFFFF in word 0x28D. The stock
 * sends each chunk from its request handler (S66 A0AB9D8C, A0ABA4AC). */
static int chunk_taken(unsigned int since) {
	uint64_t t0 = hal_time_us();

	while (midi.chunk_requests == since || hal_dsp_shared_get(SHARED_FRAME) != CHUNK_DONE) {
		uint64_t t = hal_time_us() - t0;

		if (t > CHUNK_TIMEOUT_US)
			return -ETIMEDOUT;
		if (t > CHUNK_SPIN_US)
			hal_msleep(1);
	}
	return 0;
}

static int download(void) {
	const uint16_t *w = midi.bank.waves;
	size_t left = midi.bank.wave_words;
	unsigned int chunk = 0, since = 0;
	int ret = 0;

	hal_dsp_flags_clear(MIDI_FLAG);
	hal_dsp_shared_set(SHARED_FRAME, CHUNK_DONE);
	midi.downloading = true;
	while (left && ret == 0) {
		unsigned int n = left > CHUNK_WORDS ? CHUNK_WORDS : (unsigned int)left;

		if (chunk && (ret = chunk_taken(since)) < 0)
			break;
		since = midi.chunk_requests;
		hal_dsp_shared_write(SHARED_CHUNK, w, n);
		hal_dsp_shared_set(SHARED_FRAME, (uint16_t)(n | (chunk == 0 ? CHUNK_FIRST : 0)));
		if ((ret = sgold_transfer(SGOLD_PIPE_CONFIG, (const uint16_t[]){0x33}, 1)) < 0)
			break;
		w += n;
		left -= n;
		chunk++;
	}
	if (ret == 0)
		ret = chunk_taken(since);
	midi.downloading = false;
	if (ret < 0)
		hal_log(HAL_LOG_ERR, "dsp: MIDI wave download failed (%d) at chunk %u, word 0x28D = 0x%04x",
		        ret, chunk, hal_dsp_shared_get(SHARED_FRAME));
	return ret;
}

static int gain_locked(void) {
	uint16_t w[5] = {0x28, fw89_board()->speaker_level, 0, 5, 5};

	if (midi.output == AUDIO_HEADSET)
		memcpy(w, sgold_route_level, sizeof(w));
	w[1] = (uint16_t)(((uint32_t)midi.gain * w[1] + 16384) >> 15);
	return sgold_transfer(SGOLD_PIPE_CONFIG, w, 5);
}

/* Back to idle after a failed start or at the stop: the PCM player's stop. */
static int close_output(void) {
	sgold_audio_irq(false);
	midi.started = false;
	hal_dsp_flags_clear(MIDI_FLAG);
	int ret = sgold_audio_clock(SGOLD_PIPE_OUTPUT, false, true);
	int closed = sgold_output_close();

	dsp_power_release();
	return ret < 0 ? ret : closed;
}

static int start_locked(const uint16_t *frame) {
	int ret;

	if (midi.running || sgold_ima_running())
		return -EBUSY;
	if (midi.bank_err)
		return midi.bank_err > 0 ? -ENOENT : midi.bank_err;
	memset((void *)midi.full, 0, sizeof(midi.full));
	midi.fill = midi.play = 0;
	midi.off_left = 0;
	midi.missed = 0;
	hal_sem_destroy(&midi.free);
	hal_sem_destroy(&midi.drained);
	hal_sem_init(&midi.free, RING);
	hal_sem_init(&midi.drained, 0);
	if ((ret = dsp_power_hold()) < 0)
		return ret;
	midi.running = true;
	midi.restarts = dsp_restart_count();
	ret = sgold_audio_irq(false);
	if (ret == 0)
		ret = sgold_output_open(true);
	if (ret == 0)
		ret = sgold_audio_irq(true);
	if (ret == 0)
		ret = download();
	if (ret == 0) {
		hal_dsp_shared_write(SHARED_FRAME, frame, FRAME);
		hal_dsp_flags_set(MIDI_FLAG);
		midi.started = true;
		ret = sgold_audio_clock(SGOLD_PIPE_OUTPUT, true, true);
	}
	if (ret == 0 && midi.gain != GAIN_UNITY)
		ret = gain_locked();
	if (ret < 0) {
		close_output();
		midi.running = false;
	}
	return ret;
}

static int stop_locked(void) {
	uint16_t off[FRAME];

	if (!midi.running)
		return 0;
	if (midi.started && midi.restarts == dsp_restart_count()) {
		/* Let what's queued play, then the stock's five voices-off frames (S66 A0ABA444). */
		memset(off, 0, sizeof(off));
		for (unsigned int k = 0; k <= 38; k++)
			off[2 * k] = (uint16_t)(0x2000u + 4 * k);
		off[78] = 0xA0A0u;
		off[2 * LANE_WORDS] = LANE_EMPTY;
		off[3 * LANE_WORDS] = LANE_EMPTY;
		unsigned int queued = 0, missed = midi.missed;
		hal_irqstate_t state = hal_irq_save();

		for (unsigned int i = 0; i < RING; i++)
			queued += midi.full[i];
		midi.off_left = queued + OFF_FRAMES;
		hal_irq_restore(state);
		for (unsigned int i = 0; i < OFF_FRAMES; i++)
			if (queue_frame(off) < 0)
				break;
		if (!hal_sem_timedwait(&midi.drained, WRITE_TIMEOUT))
			hal_log(HAL_LOG_WARN, "dsp: no MIDI requests while stopping");
		if (missed)
			hal_log(HAL_LOG_WARN, "dsp: MIDI was late for %u frames of 20 ms", missed);
	}
	int ret = close_output();

	midi.running = false;
	return ret;
}

static int midi_init(void) {
	if (!midi.ready) {
		hal_mutex_init(&midi.lock);
		hal_sem_init(&midi.free, RING);
		hal_sem_init(&midi.drained, 0);
		midi.ready = true;
	}
	return 0;
}

#define LOCKED(call)                  \
	do {                              \
		if (midi_init() < 0)          \
			return -ENODEV;           \
		hal_mutex_lock(&midi.lock);   \
		int ret_ = (call);            \
		hal_mutex_unlock(&midi.lock); \
		return ret_;                  \
	} while (0)

int dsp_midi_start(enum audio_output output, unsigned int volume, const uint16_t *frame) {
	struct dsp_midi_bank bank;
	int ret;

	(void)volume;
	midi_init();
	midi.output = output;
	if ((ret = dsp_midi_bank(&bank)) < 0)
		return ret;
	LOCKED(start_locked(frame));
}

int dsp_midi_write(const uint16_t *frame) {
	LOCKED(!midi.running || !midi.started ? -EINVAL : queue_frame(frame));
}

/* The output's steps are sgold_audio_step()'s; the rest of audiod's level comes as a gain. */
int dsp_midi_volume(unsigned int step) {
	(void)step;
	return 0;
}

int sgold_midi_gain(uint16_t gain_q15) {
	LOCKED((midi.gain = gain_q15,
	        midi.running && midi.started ? gain_locked() : 0));
}

void sgold_midi_regain(void) {
	midi_init();
	hal_mutex_lock(&midi.lock);
	if (midi.running && midi.started && midi.gain != GAIN_UNITY)
		gain_locked();
	hal_mutex_unlock(&midi.lock);
}

int dsp_midi_stop(void) {
	LOCKED(stop_locked());
}

bool dsp_midi_running(void) {
	return midi.running;
}
