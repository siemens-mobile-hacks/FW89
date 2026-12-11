/* SPDX-License-Identifier: MIT */
/*
 * MIDI through the DSP's wavetable synth (doc/hw/dsp-midi.md): the stock start sequence and wave
 * download (facts 4-6), frames answered on the request interrupt with flag 10 (fact 7), the
 * voices-off frames and the stock stop (fact 17). The bank comes from the flash (fact 3).
 *
 * The synth runs instead of the PCM player, never beside it: they share the request interrupt,
 * the audio path and pipe 2's buffer commands (pcm.c owns that pipe; this file uses it only while
 * the PCM player is stopped, and through pcm.c's helpers).
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <board.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/audio_route.h>
#include <platform/dsp.h>

#include "dsp_internal.h"
#include "sha256.h"
#include "stream.h"

#define RING          4u
#define FRAME         DSP_MIDI_FRAME_WORDS
#define LANE_WORDS    64u
#define LANE_EMPTY    0xB800u
#define SHARED_FRAME  0x5DBu /* lanes at 0x5DB, 0x61B, 0x65B, 0x69B; also the download's count */
#define SHARED_CHUNK  0x5DCu
#define CHUNK_WORDS   255u
#define CHUNK_FIRST   0x8000u
#define CHUNK_DONE    0xFFFFu
#define MIDI_FLAG     (1u << 10)
#define WRITE_TIMEOUT 1000u /* ms without a request before the writer gives up */
/* The DSP takes a chunk within microseconds (the stock polls for it without sleeping and loads
 * all 22 in about 3 ms). The synth is already on, and within one 20 ms period it uses word 0x5DB
 * for itself, so a download that sleeps between chunks is overwritten and never ends. */
#define CHUNK_SPIN_US    5000u
#define CHUNK_TIMEOUT_US 1000000u
#define OFF_FRAMES       5u
#define RATE             32000u

/* The stock bank: table and waves (doc/hw/dsp-midi.md facts 2-3). */
#define STOCK_TABLE_WORDS 0x112Du
#define STOCK_WAVE_WORDS  0x155Du
#define TABLE_INDEX_WORDS 0x900u

static const uint8_t stock_sha256[SHA256_BYTES] = {0x97, 0x0e, 0x27, 0x68, 0x9d, 0x1e, 0x70, 0xb6,
        0x2a, 0x21, 0xd0, 0x01, 0xfc, 0xfc, 0x1f, 0xd3, 0xa4, 0x5f, 0x4d, 0x87, 0x79, 0x6e, 0x0b,
        0xb7, 0xd4, 0x23, 0x02, 0xa7, 0xed, 0xfc, 0x75, 0x32};
/* Program 0's first index words: the table's first 8 bytes in every firmware (fact 3). */
static const uint8_t signature[8] = {0x00, 0x09, 0x07, 0x09, 0x0E, 0x09, 0x15, 0x09};

static const uint16_t pre_graph[] = {0x0004, 0x602C, 0xFFFB, 0x7FFF, 0x0700, 0x0001, 0x6102};
static const uint16_t buffer_off[] = {0x0500, 0x4B6D, 0x0000, 0x03E9};
static const uint16_t buffer_on[] = {0x0500, 0x4B6D, 0x0500, 0x03E9};
static const uint16_t synth_on[] = {0x401A, 0x0001};

static struct {
	hal_mutex_t lock;
	hal_mutex_t bank_lock;
	bool ready, shut;
	bool running;
	volatile bool started; /* frames are answered on the interrupt */
	volatile bool downloading;
	volatile unsigned int chunk_requests; /* requests during the download */
	enum audio_output output;
	uint16_t ring[RING][FRAME];
	volatile bool full[RING];
	unsigned int fill, play;
	hal_sem_t free;
	hal_sem_t drained;
	volatile unsigned int off_left; /* voices-off frames still to go out */
	bool have_bank;
	int bank_err;
	unsigned int slow_chunks; /* chunks the DSP took after more than CHUNK_SPIN_US */
	struct dsp_midi_bank bank;
} midi;

/* --- The bank ------------------------------------------------------------------------------- */

static bool bank_set(const uint8_t *data, size_t size, size_t table_words) {
	if ((uintptr_t)data & 1u || table_words <= TABLE_INDEX_WORDS || size <= table_words * 2 ||
	        size % 2)
		return false;
	midi.bank.table = (const uint16_t *)(const void *)data;
	midi.bank.table_words = table_words;
	midi.bank.waves = midi.bank.table + table_words;
	midi.bank.wave_words = size / 2 - table_words;
	midi.bank.at = (uintptr_t)data;
	return midi.bank.table[0] == TABLE_INDEX_WORDS;
}

static bool stock_at(const uint8_t *p) {
	uint8_t digest[SHA256_BYTES];

	fw89_sha256(p, (STOCK_TABLE_WORDS + STOCK_WAVE_WORDS) * 2, digest);
	return memcmp(digest, stock_sha256, sizeof(digest)) == 0;
}

static int find_bank(void) {
	struct dsp_stock_entry e;
	const uint8_t *region = (const uint8_t *)FW89_FLASH_STOCK_START;

	if (dsp_stock_entry(region, FW89_FLASH_STOCK_SIZE, DSP_STOCK_MIDI_BANK, &e) == 0) {
		if (!bank_set(e.data, e.size, e.extra))
			return -EBADMSG;
		midi.bank.stock = e.size == (STOCK_TABLE_WORDS + STOCK_WAVE_WORDS) * 2 &&
		                  e.extra == STOCK_TABLE_WORDS && stock_at(e.data);
		return 0;
	}
#ifdef FW89_RAMBOOT
	/* RAM boot: the stock firmware's own bank, wherever this version keeps it. */
	const uint8_t *area = (const uint8_t *)FW89_FLASH_FW_START;
	const size_t need = (STOCK_TABLE_WORDS + STOCK_WAVE_WORDS) * 2;

	for (size_t at = 0; at + need <= FW89_FLASH_FW_SIZE; at += 2) {
		if (area[at] != signature[0] || area[at + 1] != signature[1] ||
		        memcmp(area + at, signature, sizeof(signature)) != 0 || !stock_at(area + at))
			continue;
		bank_set(area + at, need, STOCK_TABLE_WORDS);
		midi.bank.stock = true;
		return 0;
	}
#endif
	return -ENOENT;
}

int dsp_midi_bank(struct dsp_midi_bank *bank) {
	if (!midi.ready)
		return -ENODEV;
	/* Not midi.lock: the search takes a while and nothing else waits for it. */
	hal_mutex_lock(&midi.bank_lock);
	if (!midi.have_bank && !midi.bank_err) {
		uint64_t t0 = hal_time_us();

		midi.bank_err = find_bank();
		midi.have_bank = midi.bank_err == 0;
		unsigned long ms = (unsigned long)((hal_time_us() - t0) / 1000);

		if (midi.have_bank)
			hal_log(HAL_LOG_INFO, "dsp: MIDI bank at 0x%08lx (%s), %lu + %lu words, in %lu ms",
			        (unsigned long)midi.bank.at, midi.bank.stock ? "stock" : "other",
			        (unsigned long)midi.bank.table_words, (unsigned long)midi.bank.wave_words, ms);
		else
			hal_log(HAL_LOG_WARN, "dsp: no MIDI bank (%d), searched in %lu ms", midi.bank_err, ms);
	}
	int ret = midi.have_bank ? 0 : midi.bank_err;

	if (!ret)
		*bank = midi.bank;
	hal_mutex_unlock(&midi.bank_lock);
	return ret;
}

/* --- Frames --------------------------------------------------------------------------------- */

bool dsp_midi_request(void) {
	if (midi.downloading) {
		midi.chunk_requests++;
		return true;
	}
	if (!midi.started)
		return false;
	/* The DSP clears flag 10 once it has taken the frame. */
	if (hal_dsp_flags() & MIDI_FLAG)
		return true;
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
	return true;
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

/* Waits until the DSP has read the last chunk: a request since `since` (fact 21), and 0xFFFF in
 * word 0x5DB. Without sleeping first, as the stock does, then more slowly for a DSP that is busy. */
static int chunk_taken(unsigned int since) {
	uint64_t t0 = hal_time_us();

	while (midi.chunk_requests == since || hal_dsp_shared_get(SHARED_FRAME) != CHUNK_DONE) {
		uint64_t t = hal_time_us() - t0;

		if (t > CHUNK_TIMEOUT_US)
			return -ETIMEDOUT;
		if (t > CHUNK_SPIN_US)
			hal_msleep(1);
	}
	if (hal_time_us() - t0 > CHUNK_SPIN_US)
		midi.slow_chunks++;
	return 0;
}

static int download(void) {
	const uint16_t *w = midi.bank.waves;
	size_t left = midi.bank.wave_words;
	unsigned int chunk = 0, slow = midi.slow_chunks, since = 0;
	int ret = 0;

	/* A frame flag left from the last run makes the synth take the chunks as a frame: it takes
	 * the flag at the first chunk and then writes into word 0x5DB during the download. */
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
		if ((ret = dsp_audio_command(DSP_PIPE_CONFIG, DSP_CMD_MIDI_WAVES, NULL, 0)) < 0)
			break;
		w += n;
		left -= n;
		chunk++;
	}
	if (ret == 0)
		ret = chunk_taken(since);
	midi.downloading = false;
	if (midi.slow_chunks != slow)
		hal_log(HAL_LOG_WARN, "dsp: MIDI wave download: %u chunks taken late",
		        midi.slow_chunks - slow);
	if (ret < 0)
		hal_log(HAL_LOG_ERR,
		        "dsp: MIDI wave download failed (%d) at chunk %u, word 0x5DB = 0x%04x: the DSP may "
		        "answer no command until it is restarted",
		        ret, chunk, hal_dsp_shared_get(SHARED_FRAME));
	return ret;
}

/* The stock start (fact 5), up to the start command. */
static int configure(const struct dsp_personality *pe, unsigned int volume) {
	const struct dsp_jtab pre = {pre_graph, sizeof(pre_graph) / sizeof(pre_graph[0])};
	const uint16_t scal[] = {0x2000, 0x2000};
	const uint16_t mic[] = {0};
	uint16_t lib[DSP_LIB_WORDS], clock[11];
	int ret;

	dsp_audio_lib(pe, pe->midi_channels, lib);
	memcpy(clock, dsp_audio_clock(RATE), sizeof(clock));
	if (pe->midi_channels == 2)
		clock[DSP_TXCONF_WORD] = DSP_TXCONF_STEREO;
	hal_dsp_i2s_pins();
	if ((ret = dsp_audio_command(DSP_PIPE_CONFIG, DSP_CMD_DSET_SCAL, scal, 2)) < 0 ||
	        (ret = dsp_audio_command(DSP_PIPE_CONFIG, DSP_CMD_DCONF_LIB, lib, DSP_LIB_WORDS)) < 0 ||
	        (ret = dsp_audio_jtab(&pre)) < 0 ||
	        (ret = dsp_audio_command(DSP_PIPE_PCM, DSP_CMD_50, synth_on, 2)) < 0 ||
	        (ret = dsp_audio_command(DSP_PIPE_PCM, DSP_CMD_DCONF_PCMA, buffer_off, 4)) < 0 ||
	        (ret = dsp_audio_jtab(&pe->midi_graph)) < 0)
		return ret;
	if ((ret = audio_route_start(midi.output, RATE, pe->midi_channels, volume)) < 0) {
		hal_log(HAL_LOG_ERR, "dsp: PMIC routing failed (%d)", ret);
		return ret;
	}
	if ((ret = dsp_audio_command(DSP_PIPE_CONFIG, DSP_CMD_DCONF_2S, clock, 11)) < 0 ||
	        (ret = dsp_audio_volume(volume)) < 0 ||
	        (ret = dsp_audio_command(DSP_PIPE_CONFIG, DSP_CMD_DSET_MIC_MODE, mic, 1)) < 0)
		return ret;
	if (pe->after_mic.n && (ret = dsp_audio_command(DSP_PIPE_CONFIG, DSP_CMD_DCONF_JTAB,
	                                pe->after_mic.words, pe->after_mic.n)) < 0)
		return ret;
	return download();
}

/* Layer 1's traffic channel claims the DSP's XRAM. The synth's buffer (D:4B6D) wasn't probed in
 * a call, so MIDI stands aside meanwhile (doc/hw/dsp-midi.md, "Open questions"). */
static bool call_active(void) {
	bool claimed;

	dsp_xram_epoch(&claimed);
	return claimed;
}

static int start_locked(enum audio_output output, unsigned int volume, const uint16_t *frame) {
	const struct dsp_personality *pe = dsp_current_personality();
	struct dsp_info info;
	int ret;

	dsp_get_info(&info);
	if (info.state < 0)
		return info.state;
	if (midi.running || dsp_pcm_running() || call_active())
		return -EBUSY;
	if (volume > AUDIO_VOLUME_STEPS || (output != AUDIO_SPEAKER && output != AUDIO_HEADSET))
		return -EINVAL;
	if (!pe || !pe->midi_graph.n)
		return -ENOTSUP;
	if (!midi.have_bank)
		return midi.bank_err ? midi.bank_err : -ENOENT;
	if ((ret = dsp_power_hold()) < 0)
		return ret;
	midi.output = output;
	memset((void *)midi.full, 0, sizeof(midi.full));
	midi.fill = midi.play = 0;
	midi.off_left = 0;
	hal_sem_destroy(&midi.free);
	hal_sem_destroy(&midi.drained);
	hal_sem_init(&midi.free, RING);
	hal_sem_init(&midi.drained, 0);
	midi.running = true;
	if ((ret = configure(pe, volume)) < 0) {
		dsp_audio_stop_sequence(0);
		midi.running = false;
		dsp_power_release();
		return ret;
	}
	hal_dsp_shared_write(SHARED_FRAME, frame, FRAME);
	hal_dsp_flags_set(MIDI_FLAG);
	midi.started = true;
	if ((ret = dsp_audio_command(DSP_PIPE_PCM, DSP_CMD_DCONF_PCMA, buffer_on, 4)) < 0) {
		midi.started = false;
		dsp_audio_stop_sequence(0);
		midi.running = false;
		dsp_power_release();
	}
	return ret;
}

static int stop_locked(void) {
	uint16_t off[FRAME];
	int ret;

	if (!midi.running)
		return 0;
	if (midi.started) {
		/* Let what's queued play, then the five voices-off frames (fact 17). */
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
	midi.started = false;
	hal_dsp_flags_clear(MIDI_FLAG);
	ret = dsp_audio_stop_sequence(0);
	midi.running = false;
	dsp_power_release();
	return ret;
}

static int volume_locked(unsigned int step) {
	int ret;

	if (!midi.running || step > AUDIO_VOLUME_STEPS)
		return -EINVAL;
	if ((ret = dsp_audio_volume(step)) < 0)
		return ret;
	return audio_route_volume(midi.output, step);
}

int dsp_midi_init(void) {
	if (!midi.ready) {
		hal_mutex_init(&midi.lock);
		hal_mutex_init(&midi.bank_lock);
		hal_sem_init(&midi.free, RING);
		hal_sem_init(&midi.drained, 0);
		midi.ready = true;
	}
	return 0;
}

#define LOCKED(call)                  \
	do {                              \
		if (!midi.ready)              \
			return -ENODEV;           \
		hal_mutex_lock(&midi.lock);   \
		int ret_ = (call);            \
		hal_mutex_unlock(&midi.lock); \
		return ret_;                  \
	} while (0)

int dsp_midi_start(enum audio_output output, unsigned int volume, const uint16_t *frame) {
	struct dsp_midi_bank bank;
	int ret = dsp_midi_bank(&bank);

	if (ret < 0)
		return ret;
	LOCKED(midi.shut ? -ESHUTDOWN : start_locked(output, volume, frame));
}

int dsp_midi_write(const uint16_t *frame) {
	LOCKED(!midi.running || !midi.started ? -EINVAL : call_active() ? -EBUSY : queue_frame(frame));
}

int dsp_midi_volume(unsigned int step) {
	LOCKED(volume_locked(step));
}

int dsp_midi_stop(void) {
	LOCKED(stop_locked());
}

int dsp_midi_shutdown(void) {
	LOCKED((midi.shut = true, stop_locked()));
}

bool dsp_midi_running(void) {
	return midi.running;
}
