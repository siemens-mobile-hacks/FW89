/* SPDX-License-Identifier: MIT */
/* MP3 polyphase window. The ARM retains the DCT history, so pvmp3 can redo
 * the whole channel granule if any slice fails. See doc/mp3-dsp.md. */
#include <errno.h>
#include <string.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/dsp.h>

#include "dsp_fir_code.h"
#include "dsp_internal.h"
#include "dsp_mp3_code.h"
#include "mp3_window.h"

#define SHARED      (FW89_DSP_MP3_OUT - HAL_DSP_SHARED_DSP)
#define STAGE_WORDS 0x1e0u
#define BLOCK_WORDS 64u
#define TAP_WORDS   (16u * 3u)
#define PHASES      (STAGE_WORDS / (2u + 32u)) /* two offsets and 16 signed 32-bit taps */
#define SAMPLES     32u

_Static_assert(FW89_DSP_MP3_CODE >= FW89_DSP_FIR_FIR_END && FW89_DSP_MP3_MP3_END <= 0x1fc0,
        "MP3 must fit between FIR and the command table");
_Static_assert(FW89_DSP_MP3_BLOCKS >= 0x0a00 &&
                       FW89_DSP_MP3_BLOCKS + 33 * BLOCK_WORDS <= FW89_DSP_MP3_TAPS &&
                       FW89_DSP_MP3_TAPS + 32 * 2 <= 0x1c00,
        "MP3 uses FLAC channel 0 XRAM");
_Static_assert(FW89_DSP_MP3_COEFF >= 0xf600 && FW89_DSP_MP3_COEFF + 32 * 32 <= 0xfa00,
        "MP3 uses checked YRAM");
_Static_assert(SHARED >= 0x380 && SHARED + STAGE_WORDS <= 0x560, "FLAC staging area");
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "pvmp3 DCT blocks, low half first");

static struct {
	bool loaded;
	bool failed;
	bool taps;
	uint32_t epoch;
	uint16_t words[STAGE_WORDS];
	struct dsp_mp3_stats stats;
} mp3;

bool dsp_mp3_available(void) {
	return dsp_codecs_ready();
}

/* Called under the codec lock for FLAC, or with the power lock and no
 * active users at DSP restart. */
void dsp_mp3_invalidate(bool reset) {
	mp3.taps = false;
	if (reset)
		mp3.loaded = mp3.failed = false;
}

static bool available(uint32_t epoch) {
	bool claimed;
	return dsp_xram_epoch(&claimed) == epoch && !claimed;
}

/* Submit the staged words and release them even on an error. */
static int send_words(uint16_t base, uint16_t n) {
	const uint16_t params[] = {SHARED, base, n};
	int ret = dsp_pipe_command(DSP_PIPE_CONFIG, DSP_CMD_WRITE_DSP, params, 3, NULL, 0, NULL);
	dsp_staging_leave();
	return ret;
}

static int upload_table(uint16_t base, const uint16_t *src, unsigned words) {
	if (!available(mp3.epoch) || !dsp_staging_enter())
		return -ENOTSUP;
	hal_dsp_shared_write(SHARED, src, words);
	return send_words(base, words);
}

/* The 16 products alternate between two columns. Put the 17 even rows first
 * and the 16 odd rows after them. Each DSP pointer can then advance one row
 * per pair of taps, with no address calculation in the multiply loop. */
static int upload_blocks(const int32_t *blocks) {
	enum { ROWS = STAGE_WORDS / BLOCK_WORDS };
	for (unsigned first = 0; first < 33; first += ROWS) {
		unsigned n = 33 - first < ROWS ? 33 - first : ROWS;
		if (!available(mp3.epoch) || !dsp_staging_enter())
			return -ENOTSUP;
		for (unsigned i = 0; i < n; i++) {
			unsigned row = first + i;
			unsigned slot = row < 17 ? 2 * row : 2 * (row - 17) + 1;
			hal_dsp_shared_write_s32(SHARED + i * BLOCK_WORDS, blocks + slot * 32, 32);
		}
		int ret = send_words(FW89_DSP_MP3_BLOCKS + first * BLOCK_WORDS, n * BLOCK_WORDS);
		if (ret < 0)
			return ret;
	}
	return 0;
}

static int prepare(const int32_t *blocks, const int32_t *window, uint32_t epoch) {
	if (mp3.failed)
		return -ENODEV;
	if (!mp3.loaded) {
		/* The generator emits the route last, after its target. */
		for (unsigned i = 0; i < FW89_DSP_MP3_RECORDS; i++) {
			const struct fw89_dsp_record *r = &fw89_dsp_mp3_records[i];
			int ret = dsp_write_prog(r->address, r->data, r->words);
			if (ret < 0)
				return ret;
		}
		mp3.loaded = true;
	}
	if (!mp3.taps || mp3.epoch != epoch) {
		mp3.taps = false;
		mp3.epoch = epoch;
		for (unsigned i = 0; i < 32; i += PHASES) {
			unsigned n = 32 - i < PHASES ? 32 - i : PHASES;
			uint16_t *coeff = mp3.words + n * 2;
			for (unsigned j = 0; j < n; j++) {
				uint16_t taps[TAP_WORDS];
				mp3_window_table(taps, window, i + j, 1);
				for (unsigned k = 0; k < 16; k++) {
					unsigned at = 16 * j + k;
					uint16_t lo = taps[3 * k + 1];

					/* Signed low half. Carry its sign into the high
					 * half so hi*65536 + (int16_t)lo stays exact. */
					if (k < 2)
						mp3.words[2 * j + k] = taps[3 * k] % BLOCK_WORDS;
					coeff[2 * at] = lo;
					coeff[2 * at + 1] = taps[3 * k + 2] + (lo >> 15);
				}
			}
			int ret = upload_table(FW89_DSP_MP3_TAPS + i * 2, mp3.words, n * 2);
			if (!ret)
				ret = upload_table(FW89_DSP_MP3_COEFF + i * 32, coeff, n * 32);
			if (ret < 0)
				return ret;
		}
		mp3.taps = true;
	}
	return upload_blocks(blocks);
}

static int run(int16_t *pcm, int channels) {
	/* Six two-slot commands, then three. Each pair must return to the
	 * stock dispatcher before its PCM interrupt deadline. */
	enum { GROUP = 12 };
	_Static_assert(GROUP * SAMPLES <= STAGE_WORDS, "MP3 output group");
	for (unsigned first = 0; first < 18; first += GROUP) {
		uint16_t params[3 * GROUP];

		unsigned slots = 18 - first < GROUP ? 18 - first : GROUP;
		for (unsigned i = 0; i < slots; i++) {
			for (unsigned k = 0; k < 2; k++) {
				unsigned slot = 17 - first - i + k;
				unsigned row = (slot & 1) * 17 + slot / 2;
				params[3 * i + k] = FW89_DSP_MP3_BLOCKS + row * BLOCK_WORDS;
			}
			params[3 * i + 2] = FW89_DSP_MP3_OUT + i * SAMPLES;
		}
		if (!available(mp3.epoch) || !dsp_staging_enter())
			return -ENOTSUP;
		uint64_t start = hal_time_us();
		int ret = dsp_codec_group(DSP_CMD_MP3_WINDOW, params, 6, slots / 2);
		uint32_t us = (uint32_t)(hal_time_us() - start);
		mp3.stats.wait_us += us;
		if (us > mp3.stats.max_slice_us)
			mp3.stats.max_slice_us = us;
		if (!ret)
			hal_dsp_shared_read_stride(SHARED, (uint16_t *)(pcm + first * SAMPLES * channels),
			        slots * SAMPLES, channels);
		dsp_staging_leave();
		if (ret < 0)
			return ret;
		mp3.stats.slices += slots / 2;
	}
	return available(mp3.epoch) ? 0 : -ENOTSUP;
}

int dsp_mp3_window(const int32_t *blocks, const int32_t *window, int16_t *pcm, int channels) {
	if (!dsp_mp3_available() || (channels != 1 && channels != 2))
		return -ENOTSUP;
	hal_mutex_lock(&dsp_codec_lock);
	uint64_t start = hal_time_us();
	bool claimed;
	uint32_t epoch = dsp_xram_epoch(&claimed);
	int ret = claimed ? -ENOTSUP : dsp_power_hold();
	if (ret == 0) {
		ret = prepare(blocks, window, epoch);
		if (!ret)
			ret = run(pcm, channels);
		if (ret < 0 && ret != -ENOTSUP && ret != -EBUSY && ret != -ENODEV) {
			mp3.failed = true;
			mp3.stats.errors++;
			hal_log(HAL_LOG_WARN, "dsp: MP3 window off after error %d", ret);
		}
		dsp_power_release();
	}
	if (ret < 0)
		mp3.stats.fallback++;
	else
		mp3.stats.granules++;
	mp3.stats.busy_us += hal_time_us() - start;
	hal_mutex_unlock(&dsp_codec_lock);
	return ret;
}

void dsp_mp3_get_stats(struct dsp_mp3_stats *out, bool reset) {
	if (!dsp_mp3_available()) {
		memset(out, 0, sizeof(*out));
		return;
	}
	hal_mutex_lock(&dsp_codec_lock);
	*out = mp3.stats;
	if (reset)
		memset(&mp3.stats, 0, sizeof(mp3.stats));
	hal_mutex_unlock(&dsp_codec_lock);
}
