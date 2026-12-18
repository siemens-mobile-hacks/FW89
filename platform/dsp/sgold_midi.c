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
#ifndef FW89_RAMBOOT
#include <fw89_audio.h>
#endif
#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/dsp.h>
#include <platform/sgold_ima.h>

#include "sgold_internal.h"
#include "sha256.h"

#define RING             4u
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
#define GAIN_UNITY       0x4000u /* command 28's first word while the stock plays */

/* The SGOLD bank (doc/hw/sgold-s66-dsp.md "Stock MIDI"): the same bytes in every SGOLD stock. */
#define TABLE_WORDS  0xD0Eu
#define WAVE_WORDS   0x1575u
#define TABLE_OFFSET 0x9bcec   /* S66 v34: the table is in initialised data */
#define WAVE_OFFSET  0x134de38 /* S66 v34 */

#ifdef FW89_RAMBOOT
static const uint8_t table_sha256[SHA256_BYTES] = {0xf0, 0x0b, 0x6f, 0xc5, 0x06, 0xd7, 0x2c, 0xb6,
        0x06, 0xae, 0xb1, 0xe6, 0x58, 0xb4, 0x88, 0xc6, 0xb5, 0xb0, 0xae, 0x66, 0x2b, 0x66, 0xf2,
        0x89, 0xa2, 0xce, 0xda, 0x86, 0x1f, 0xbd, 0x91, 0xf0};
static const uint8_t wave_sha256[SHA256_BYTES] = {0x2a, 0xbf, 0x5e, 0x2f, 0x1b, 0x10, 0x3f, 0xa2,
        0xe8, 0xfb, 0xd2, 0x3e, 0xf5, 0x81, 0x1f, 0x89, 0xb8, 0xfc, 0xb2, 0xbb, 0x7b, 0x70, 0xdb,
        0xc0, 0xc2, 0x7d, 0x08, 0x65, 0x84, 0x67, 0x3c, 0xb4};
#elif !defined(FW89_AUDIO_MIDI_TABLE)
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
	uint16_t gain;
	int bank_err; /* 1: not looked for yet */
	struct dsp_midi_bank bank;
} midi = {.bank_err = 1, .gain = GAIN_UNITY};

/* --- The bank ------------------------------------------------------------------------------- */

static int find_bank(void) {
#ifdef FW89_RAMBOOT
	/* RAM boot over the S66 v34 the DSP stream identified: its own bank, checked. */
	const uint8_t *table = (const uint8_t *)(FW89_FLASH_BASE + TABLE_OFFSET);
	const uint8_t *waves = (const uint8_t *)(FW89_FLASH_BASE + WAVE_OFFSET);
	uint8_t digest[SHA256_BYTES];

	fw89_sha256(table, TABLE_WORDS * 2, digest);
	if (memcmp(digest, table_sha256, sizeof(digest)) != 0)
		return -ENOENT;
	fw89_sha256(waves, WAVE_WORDS * 2, digest);
	if (memcmp(digest, wave_sha256, sizeof(digest)) != 0)
		return -ENOENT;
#else
	/* Bundled from the owner's fullflash and checked at build time (tools/sgold/audio.py). */
	const uint8_t *table = FW89_AUDIO_MIDI_TABLE;
	const uint8_t *waves = FW89_AUDIO_MIDI_WAVES;
#endif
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
		for (unsigned int k = 0; k < FRAME / LANE_WORDS; k++)
			hal_dsp_shared_set(SHARED_FRAME + k * LANE_WORDS, LANE_EMPTY);
	}
	hal_dsp_flags_set(MIDI_FLAG);
}

static int queue_frame(const uint16_t *frame) {
	if (!hal_sem_timedwait(&midi.free, WRITE_TIMEOUT))
		return -ETIMEDOUT;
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
	return sgold_transfer(SGOLD_PIPE_CONFIG, (const uint16_t[]){0x28, midi.gain, 0, 5, 5}, 5);
}

/* Back to idle after a failed start or at the stop: the PCM player's stop. */
static int close_output(void) {
	sgold_audio_irq(false);
	midi.started = false;
	hal_dsp_flags_clear(MIDI_FLAG);
	int ret = sgold_audio_clock(SGOLD_PIPE_OUTPUT, false, true);
	int idle = sgold_audio_idle();
	bool muted = hal_s66_speaker(false);

	return ret < 0 ? ret : idle < 0 ? idle : muted ? 0 : -EIO;
}

static int start_locked(const uint16_t *frame) {
	int ret;

	if (midi.running || sgold_ima_running())
		return -EBUSY;
	if (midi.bank_err)
		return midi.bank_err > 0 ? -ENOENT : midi.bank_err;
	if (!sgold_audio_route_ok())
		return -EBADMSG;
	memset((void *)midi.full, 0, sizeof(midi.full));
	midi.fill = midi.play = 0;
	midi.off_left = 0;
	hal_sem_destroy(&midi.free);
	hal_sem_destroy(&midi.drained);
	hal_sem_init(&midi.free, RING);
	hal_sem_init(&midi.drained, 0);
	if ((ret = sgold_audio_irq(false)) < 0)
		return ret;
	midi.running = true;
	ret = sgold_audio_setup(true);
	if (ret == 0 && !hal_s66_speaker_rate(true, true))
		ret = -EIO;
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
	if (midi.started) {
		/* Let what's queued play, then the stock's five voices-off frames (S66 A0ABA444). */
		memset(off, 0, sizeof(off));
		for (unsigned int k = 0; k <= 38; k++)
			off[2 * k] = (uint16_t)(0x2000u + 4 * k);
		off[78] = 0xA0A0u;
		off[2 * LANE_WORDS] = LANE_EMPTY;
		off[3 * LANE_WORDS] = LANE_EMPTY;
		unsigned int queued = 0;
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
	if (output != AUDIO_SPEAKER)
		return -ENOTSUP;
	midi_init();
	if ((ret = dsp_midi_bank(&bank)) < 0)
		return ret;
	LOCKED(start_locked(frame));
}

int dsp_midi_write(const uint16_t *frame) {
	LOCKED(!midi.running || !midi.started ? -EINVAL : queue_frame(frame));
}

/* The speaker route has no volume steps: audiod's level comes as a gain. */
int dsp_midi_volume(unsigned int step) {
	(void)step;
	return 0;
}

int sgold_midi_gain(uint16_t gain_q15) {
	LOCKED((midi.gain = (uint16_t)(((uint32_t)gain_q15 * GAIN_UNITY + 16384) >> 15),
	        midi.running && midi.started ? gain_locked() : 0));
}

int dsp_midi_stop(void) {
	LOCKED(stop_locked());
}

bool dsp_midi_running(void) {
	return midi.running;
}
