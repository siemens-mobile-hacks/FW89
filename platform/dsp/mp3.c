/* SPDX-License-Identifier: MIT */
/* MP3 DCT and polyphase window. ARM retains the raw history, so pvmp3 can redo
 * the whole channel granule if any slice fails. See doc/mp3-dsp.md. */
#include <errno.h>
#include <string.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/dsp.h>

#include "dsp_fir_code.h"
#include "dsp_internal.h"
#include "dsp_profile.h"
#include "dsp_mp3_code.h"
#include "dsp_mp3_dct.h"
#include "mp3_window.h"

#define SHARED      (FW89_DSP_MP3_OUT - HAL_DSP_SHARED_DSP)
#define STAGE_WORDS 0x1e0u
#define BLOCK_WORDS 64u
#define BANK1       (FW89_DSP_MP3_TAPS + 64u)
#define TAP_WORDS   (16u * 3u)
#define PHASES      (STAGE_WORDS / (2u + 32u)) /* two offsets and 16 signed 32-bit taps */
#define SAMPLES     32u

_Static_assert(FW89_DSP_MP3_CODE >= FW89_DSP_FIR_FIR_END && FW89_DSP_MP3_MP3_END <= 0x1fc0,
        "MP3 must fit between FIR and the command table");
_Static_assert(FW89_DSP_MP3_BLOCKS >= 0x0a00 &&
                       FW89_DSP_MP3_BLOCKS + 33 * BLOCK_WORDS <= FW89_DSP_DCT_WORK &&
                       FW89_DSP_DCT_INPUT + BLOCK_WORDS <= FW89_DSP_MP3_TAPS &&
                       BANK1 + 33 * BLOCK_WORDS <= 0x1c00,
        "MP3 uses FLAC channel 0 XRAM");
_Static_assert(FW89_DSP_DCT_DCT >= 0x1a5e && FW89_DSP_DCT_DCT_END <= 0x1e50,
        "MP3 transform must fit the codec overlay");
_Static_assert(FW89_DSP_DCT_SCALE >= 0xf580 && FW89_DSP_DCT_SCALE + 96 <= FW89_DSP_MP3_COEFF,
        "MP3 transform scales use checked YRAM");
_Static_assert(FW89_DSP_MP3_COEFF >= 0xf600 && FW89_DSP_MP3_COEFF + 32 * 32 <= 0xfa00,
        "MP3 uses checked YRAM");
_Static_assert(SHARED >= 0x380 && SHARED + STAGE_WORDS <= 0x560, "FLAC staging area");
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "pvmp3 DCT blocks, low half first");

static struct {
	bool loaded;
	bool failed;
	bool taps;
	uint32_t epoch;
	unsigned serial;
	unsigned ticket[2];
	unsigned next;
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
	mp3.ticket[0] = mp3.ticket[1] = 0;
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
	DSP_TRANSFER(DSP_CMD_WRITE_DSP, false, hal_dsp_shared_write(SHARED, src, words));
	return send_words(base, words);
}

/* The 16 products alternate between two columns. Put the 17 even rows first
 * and the 16 odd rows after them. Each DSP pointer can then advance one row
 * per pair of taps, with no address calculation in the multiply loop. */
static uint16_t row(uint16_t base, unsigned slot) {
	return base + ((slot & 1) * 17 + slot / 2) * BLOCK_WORDS;
}

/* Only needed after an ARM granule or reset. The ARM maintains these 15
 * transformed rows while decoding locally. */
static int upload_history(uint16_t base, const int32_t *blocks) {
	enum {
		ROWS = STAGE_WORDS / BLOCK_WORDS
	};
	for (unsigned parity = 0; parity < 2; parity++) {
		for (unsigned slot = 18 + parity; slot < 33; slot += ROWS * 2) {
			unsigned n = (34 - slot) / 2;
			if (n > ROWS)
				n = ROWS;
			if (!available(mp3.epoch) || !dsp_staging_enter())
				return -ENOTSUP;
			for (unsigned i = 0; i < n; i++)
				DSP_TRANSFER(DSP_CMD_WRITE_DSP, false,
				        hal_dsp_shared_write_s32(SHARED + i * BLOCK_WORDS,
				                blocks + (slot + 2 * i - 18) * SAMPLES, SAMPLES));
			int ret = send_words(row(base, slot), n * BLOCK_WORDS);
			if (ret < 0)
				return ret;
		}
	}
	return 0;
}

static int group(uint16_t id, const uint16_t *params, unsigned width, unsigned count) {
	uint64_t start = hal_time_us();
	int ret = dsp_codec_group(id, params, width, count);
	uint32_t us = (uint32_t)(hal_time_us() - start);
	mp3.stats.wait_us += us;
	if (us > mp3.stats.max_slice_us)
		mp3.stats.max_slice_us = us;
	if (!ret)
		mp3.stats.slices += count;
	return ret;
}

/* Three rows per command fit the PCM interrupt budget. Stage six at once
 * and chain the second command from IRQ2. Before overwriting an old row,
 * command 59 moves it into the history area of this channel's bank. */
static int transform(uint16_t base, const int32_t *blocks, bool warm) {
	enum {
		ROWS = 6,
		WIDTH = 10
	};
	_Static_assert(ROWS * BLOCK_WORDS <= STAGE_WORDS, "MP3 input group");
	_Static_assert((FW89_DSP_MP3_OUT & 64) == 0 && BLOCK_WORDS == 64 && ROWS % 2 == 0,
	        "DCT command uses bit 6 to identify odd time slots");
	for (unsigned first = 0; first < 18; first += ROWS) {
		uint16_t params[2 * WIDTH] = {0};
		for (unsigned i = 0; i < ROWS; i++) {
			uint16_t *p = params + (i / 3) * WIDTH + (i % 3) * 3;
			unsigned slot = first + i;
			p[0] = FW89_DSP_MP3_OUT + i * BLOCK_WORDS;
			p[1] = row(base, slot);
			if (warm && slot < 15)
				p[2] = row(base, slot + 18);
		}
		if (!available(mp3.epoch) || !dsp_staging_enter())
			return -ENOTSUP;
		DSP_TRANSFER(
		        DSP_CMD_MP3_DCT, false, hal_dsp_shared_transpose6(SHARED, blocks + 17 - first, 18));
		int ret = group(DSP_CMD_MP3_DCT, params, WIDTH, 2);
		dsp_staging_leave();
		if (ret < 0)
			return ret;
	}
	return 0;
}

static int prepare(const int32_t *window, uint32_t epoch) {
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
	if (!dsp_overlay_resident(DSP_OVERLAY_MP3)) {
		dsp_overlay_replace(DSP_OVERLAY_NONE);
		for (unsigned i = 1; i < FW89_DSP_DCT_RECORDS; i++) {
			const struct fw89_dsp_record *r = &fw89_dsp_dct_records[i];
			int ret = dsp_write_prog(r->address, r->data, r->words);
			if (ret < 0)
				return ret;
		}
		dsp_overlay_replace(DSP_OVERLAY_MP3);
		dsp_mp3_invalidate(false);
	}
	if (!mp3.taps || mp3.epoch != epoch) {
		dsp_mp3_invalidate(false);
		mp3.epoch = epoch;
		const struct fw89_dsp_record *scale = &fw89_dsp_dct_records[0];
		int status = upload_table(scale->address, scale->data, scale->words);
		if (status < 0)
			return status;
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
	return 0;
}

static int run(uint16_t base, int16_t *pcm, int channels) {
	/* Six two-slot commands, then three. Each pair must return to the
	 * stock dispatcher before its PCM interrupt deadline. */
	enum {
		GROUP = 12
	};
	_Static_assert(GROUP * SAMPLES <= STAGE_WORDS, "MP3 output group");
	for (unsigned first = 0; first < 18; first += GROUP) {
		uint16_t params[3 * GROUP];

		unsigned slots = 18 - first < GROUP ? 18 - first : GROUP;
		for (unsigned i = 0; i < slots; i++) {
			for (unsigned k = 0; k < 2; k++) {
				unsigned slot = 17 - first - i + k;
				params[3 * i + k] = row(base, slot);
			}
			params[3 * i + 2] = FW89_DSP_MP3_OUT + i * SAMPLES;
		}
		if (!available(mp3.epoch) || !dsp_staging_enter())
			return -ENOTSUP;
		int ret = group(DSP_CMD_MP3_WINDOW, params, 6, slots / 2);
		if (!ret)
			DSP_TRANSFER(DSP_CMD_MP3_WINDOW, true,
			        hal_dsp_shared_read_stride(SHARED,
			                (uint16_t *)(pcm + first * SAMPLES * channels), slots * SAMPLES,
			                channels));
		dsp_staging_leave();
		if (ret < 0)
			return ret;
	}
	return available(mp3.epoch) ? 0 : -ENOTSUP;
}

int dsp_mp3_window(const int32_t *blocks, const int32_t *history, const int32_t *window,
        int16_t *pcm, int channels, unsigned *cookie) {
	if (!dsp_mp3_available() || (channels != 1 && channels != 2))
		return -ENOTSUP;
	hal_mutex_lock(&dsp_codec_lock);
	uint64_t start = hal_time_us();
	bool claimed;
	uint32_t epoch = dsp_xram_epoch(&claimed);
	int ret = claimed ? -ENOTSUP : dsp_power_hold();
	if (ret == 0) {
		ret = prepare(window, epoch);
		/* Never evict a valid bank and leave its owner trusting stale
		 * history. Publish a fresh ticket only after all PCM is ready. */
		unsigned bank = *cookie ? mp3.ticket[0] != *cookie : mp3.next;
		if (!ret && *cookie && mp3.ticket[bank] != *cookie)
			ret = -ENOTSUP;
		if (!ret) {
			uint16_t base = bank ? BANK1 : FW89_DSP_MP3_BLOCKS;
			mp3.ticket[bank] = 0;
			if (!*cookie)
				ret = upload_history(base, history);
			if (!ret)
				ret = transform(base, blocks, *cookie != 0);
			if (!ret)
				ret = run(base, pcm, channels);
			if (!ret) {
				if (!++mp3.serial)
					++mp3.serial;
				mp3.ticket[bank] = *cookie = mp3.serial;
				mp3.next = 1 - bank;
			}
		}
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
