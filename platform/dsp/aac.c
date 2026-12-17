/* SPDX-License-Identifier: MIT */
/* AAC IMDCT transforms (doc/aac-dsp.md). The output is PacketVideo scratch.
 * On any failure the caller still has the untouched input coefficients. */
#include <errno.h>
#include <string.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/dsp.h>

#include "dsp_aac_code.h"
#include "dsp_internal.h"
#include "dsp_profile.h"
#include "dsp_flac_code.h"

#define SHARED (FW89_DSP_AAC_SHARED - HAL_DSP_SHARED_DSP)
#define PAIRS  80u

_Static_assert(FW89_DSP_AAC_CODE >= FW89_DSP_FLAC_FLAC_END && FW89_DSP_AAC_AAC_END <= 0x1eb0,
        "AAC must fit in the checked program range after FLAC");
_Static_assert(SHARED >= 0x380 && SHARED + PAIRS * 6 <= 0x560, "codec staging words");
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "low word first");

static struct {
	bool loaded;
	bool failed;
	uint32_t words[PAIRS * 3];
	uint16_t index[PAIRS];
	struct dsp_aac_stats stats;
} aac;

bool dsp_aac_available(void) {
	return dsp_codecs_ready();
}

void dsp_aac_reset(void) {
	aac.failed = aac.loaded = false;
}

static int load(void) {
	if (aac.failed)
		return -ENODEV;
	if (aac.loaded)
		return 0;
	/* Program first and command table branch last. */
	for (unsigned i = 0; i < FW89_DSP_AAC_RECORDS; i++) {
		const struct fw89_dsp_record *r = &fw89_dsp_aac_records[i];
		int ret = dsp_write_prog(r->address, r->data, r->words);
		if (ret < 0)
			return ret;
	}
	aac.loaded = true;
	return 0;
}

static uint32_t normalize(int32_t v, int shift) {
	return shift < 0 ? (uint32_t)(v >> 1) : (uint32_t)v << shift;
}

static int rotate(const int32_t *data, const int32_t *twiddle, int32_t *out, int shift,
        unsigned pairs, int post) {
	for (unsigned i = 0; i < pairs;) {
		/* PacketVideo pairs ascending even and descending odd coefficients.
		 * Both outputs vanish for (0, 0). Keep those pairs off the bus
		 * and gather the rest with their own twiddles, in input order. */
		unsigned n = 0;
		while (i < pairs && n < PAIRS) {
			unsigned k = 2 * i++;
			uint32_t x, y;
			if (post) {
				/* The long FFT interleaves two 256-point halves.
				 * The short FFT reverses three base-four digits. */
				unsigned j = k / 2;
				unsigned pos = pairs == 512 ? (j >> 1) + 256 * (j & 1)
				                            : (j >> 4) + (j & 12) + ((j & 3) << 4);
				x = data[2 * pos];
				y = data[2 * pos + 1];
			} else {
				x = normalize(data[k], shift);
				y = normalize(data[2 * pairs - 1 - k], shift);
			}
			if (!(x | y)) {
				out[k] = out[k + 1] = 0;
				continue;
			}
			if (x == 0x80000000u)
				return -ENOTSUP; /* the ARM negates x in 32 bits */
			aac.index[n] = k;
			aac.words[2 * n] = x;
			aac.words[2 * n + 1] = y;
			aac.words[2 * PAIRS + n] = twiddle[k / 2];
			n++;
		}
		if (!n)
			break;
		const uint16_t params[] = {n, FW89_DSP_AAC_SHARED + 4 * n};
		if (n < PAIRS)
			memmove(aac.words + 2 * n, aac.words + 2 * PAIRS, n * sizeof(*twiddle));
		if (!dsp_staging_enter())
			return -ENOTSUP;
		DSP_TRANSFER(DSP_CMD_AAC_ROTATE, false,
		        hal_dsp_shared_write(SHARED, (const uint16_t *)(const void *)aac.words, 6 * n));
		while (hal_sem_timedwait(&dsp_codec_done, 0))
			; /* Drain a late completion after a timeout. */
		uint64_t start = hal_time_us();
		int ret = dsp_pipe_command(
		        DSP_PIPE_CONFIG, DSP_CMD_AAC_ROTATE, params, 2, NULL, 0, &dsp_codec_done);
		uint32_t us = (uint32_t)(hal_time_us() - start);
		aac.stats.wait_us += us;
		if (us > aac.stats.max_slice_us)
			aac.stats.max_slice_us = us;
		if (!ret)
			DSP_TRANSFER(DSP_CMD_AAC_ROTATE, true,
			        hal_dsp_shared_read(SHARED, (uint16_t *)(void *)aac.words, 4 * n));
		dsp_staging_leave();
		if (ret < 0)
			return ret;
		aac.stats.slices++;
		for (unsigned j = 0; j < n; j++) {
			unsigned k = aac.index[j];
			out[k] = (int32_t)aac.words[2 * j];
			out[k + 1] = (int32_t)aac.words[2 * j + 1];
		}
	}
	return 0;
}

static int fft_command(const uint16_t *params, unsigned width) {
	uint64_t start = hal_time_us();
	int ret = dsp_codec_group(DSP_CMD_AAC_FFT, params, width, 1);
	if (!ret)
		aac.stats.slices++;
	uint32_t us = (uint32_t)(hal_time_us() - start);
	aac.stats.wait_us += us;
	if (us > aac.stats.max_slice_us)
		aac.stats.max_slice_us = us;
	return ret;
}

static int fft_slice(const int32_t *data, const int32_t *twiddle, int32_t *out, int exponent,
        unsigned selector) {
	if (!dsp_staging_enter())
		return -ENOTSUP;
	/* For a 256-point first stage, gather sixteen butterflies from
	 * four legs spaced 64 complex samples apart. Only j=0 has unity
	 * coefficients. The other stages use contiguous 64-point blocks. */
	if (selector) {
		for (unsigned leg = 0; leg < 4; leg++)
			DSP_TRANSFER(DSP_CMD_AAC_FFT, false,
			        hal_dsp_shared_write_s32(SHARED + 64 * leg, data + 128 * leg, 32));
		DSP_TRANSFER(DSP_CMD_AAC_FFT, false,
		        hal_dsp_shared_write_s32(SHARED + 256, twiddle, selector == 1 ? 45 : 48));
	} else {
		DSP_TRANSFER(DSP_CMD_AAC_FFT, false, hal_dsp_shared_write_s32(SHARED, data, 128));
		DSP_TRANSFER(DSP_CMD_AAC_FFT, false, hal_dsp_shared_write_s32(SHARED + 256, twiddle, 54));
	}
	const uint16_t params[] = {exponent, selector};
	int ret = fft_command(params, 2);
	if (!ret && selector) {
		for (unsigned leg = 0; leg < 4; leg++)
			DSP_TRANSFER(DSP_CMD_AAC_FFT, true,
			        hal_dsp_shared_read(
			                SHARED + 64 * leg, (uint16_t *)(void *)(out + 128 * leg), 64));
	} else if (!ret) {
		DSP_TRANSFER(
		        DSP_CMD_AAC_FFT, true, hal_dsp_shared_read(SHARED, (uint16_t *)(void *)out, 256));
	}
	dsp_staging_leave();
	return ret;
}

/* PacketVideo's split has two unweighted pairs. The rest use the same
 * 127 twiddles twice, with a quarter turn for the second branch. */
static int split(const int32_t *data, const int32_t *twiddle, int32_t *out, int exponent) {
	for (unsigned branch = 0; branch < 2; branch++) {
		unsigned base = 256 * branch;
		for (unsigned i = 0; i < 2; i++) {
			uint32_t x = data[base + i], y = data[base + 512 + i];
			out[base + i] = (int32_t)(x + y) >> exponent;
			int32_t diff = (int32_t)(x - y) >> exponent;
			out[base + 512 + (i ^ branch)] = branch && !i ? -diff : diff;
		}
		for (unsigned j = 1; j < 128;) {
			unsigned n = 128 - j < 40 ? 128 - j : 40;
			for (unsigned i = 0; i < n; i++) {
				unsigned k = base + 2 * (j + i);
				aac.words[4 * i] = data[k];
				aac.words[4 * i + 1] = data[k + 1];
				aac.words[4 * i + 2] = data[k + 512];
				aac.words[4 * i + 3] = data[k + 513];
			}
			if (!dsp_staging_enter())
				return -ENOTSUP;
			DSP_TRANSFER(DSP_CMD_AAC_FFT, false,
			        hal_dsp_shared_write(SHARED, (const uint16_t *)(const void *)aac.words, 8 * n));
			DSP_TRANSFER(DSP_CMD_AAC_FFT, false,
			        hal_dsp_shared_write_s32(SHARED + 320, twiddle + j - 1, n));
			const uint16_t params[] = {exponent, 3, branch, n};
			int ret = fft_command(params, 4);
			if (!ret)
				DSP_TRANSFER(DSP_CMD_AAC_FFT, true,
				        hal_dsp_shared_read(SHARED, (uint16_t *)(void *)aac.words, 8 * n));
			dsp_staging_leave();
			if (ret)
				return ret;
			for (unsigned i = 0; i < n; i++) {
				unsigned k = base + 2 * (j + i);
				out[k] = aac.words[4 * i];
				out[k + 1] = aac.words[4 * i + 1];
				out[k + 512] = aac.words[4 * i + 2];
				out[k + 513] = aac.words[4 * i + 3];
			}
			j += n;
		}
	}
	return 0;
}

/* Unlike command 56, the FFT shares program memory with FLAC and MP3.
 * Only publish the route after the entire overlay has loaded. */
static int fft(
        const int32_t *data, const int32_t *twiddle, int32_t *out, int exponent, unsigned points) {
	_Static_assert(FW89_DSP_AAC_FFT_CODE >= 0x1a5e &&
	                       FW89_DSP_AAC_FFT_FFT_END <= FW89_DSP_AAC_FFT_SPLIT &&
	                       FW89_DSP_AAC_FFT_SPLIT_END <= FW89_DSP_AAC_CODE,
	        "AAC FFT program overlay");
	_Static_assert(FW89_DSP_AAC_FFT_SHARED == FW89_DSP_AAC_SHARED &&
	                       FW89_DSP_AAC_FFT_TWIDDLE == FW89_DSP_AAC_SHARED + 256 &&
	                       FW89_DSP_AAC_FFT_SCRATCH == FW89_DSP_AAC_SHARED + 364,
	        "AAC FFT staging");
	if (!dsp_overlay_resident(DSP_OVERLAY_AAC)) {
		dsp_overlay_replace(DSP_OVERLAY_NONE);
		for (unsigned i = 0; i < FW89_DSP_AAC_FFT_RECORDS; i++) {
			const struct fw89_dsp_record *r = &fw89_dsp_aac_fft_records[i];
			int ret = dsp_write_prog(r->address, r->data, r->words);
			if (ret < 0)
				return ret;
		}
		dsp_overlay_replace(DSP_OVERLAY_AAC);
	}
	if (points == 512)
		return split(data, twiddle, out, exponent);
	if (points == 64)
		return fft_slice(data, twiddle, out, exponent, 0);
	for (unsigned j = 0; j < 64; j += 16) {
		int ret = fft_slice(data + 2 * j, twiddle, out + 2 * j, 0, j ? 2 : 1);
		if (ret)
			return ret;
		twiddle += j ? 48 : 45;
	}
	for (unsigned i = 0; i < 512; i += 128) {
		int ret = fft_slice(out + i, twiddle, out + i, 0, 0);
		if (ret)
			return ret;
	}
	return 0;
}

static int transform(const int32_t *data, const int32_t *twiddle, int32_t *out, int shift,
        unsigned count, int post, bool is_fft) {
	if (!dsp_aac_available())
		return -ENOTSUP;
	hal_mutex_lock(&dsp_codec_lock);
	uint64_t start = hal_time_us();
	bool claimed;
	dsp_xram_epoch(&claimed); /* defer to a traffic channel */
	int ret = claimed ? -ENOTSUP : dsp_power_hold();
	if (ret == 0) {
		ret = load();
		if (!ret)
			ret = is_fft ? fft(data, twiddle, out, shift, count)
			             : rotate(data, twiddle, out, shift, count, post);
		if (ret < 0 && ret != -ENOTSUP && ret != -EBUSY && ret != -ENODEV) {
			aac.failed = true;
			aac.stats.errors++;
			hal_log(HAL_LOG_WARN, "dsp: AAC transform off after error %d", ret);
		}
		dsp_power_release();
	}
	if (ret < 0)
		aac.stats.fallback++;
	else if (is_fft)
		aac.stats.ffts++;
	else
		aac.stats.rotations++;
	aac.stats.busy_us += hal_time_us() - start;
	hal_mutex_unlock(&dsp_codec_lock);
	return ret;
}

int dsp_aac_rotate(const int32_t *data, const int32_t *twiddle, int32_t *out, int shift,
        unsigned pairs, int post) {
	if ((pairs != 64 && pairs != 512) || shift < -1 || shift > 30)
		return -ENOTSUP;
	return transform(data, twiddle, out, shift, pairs, post, false);
}

int dsp_aac_fft(
        const int32_t *data, const int32_t *twiddle, int32_t *out, int exponent, unsigned points) {
	if (!((points == 512 && exponent >= 4 && exponent <= 8) || (points == 256 && exponent == 0) ||
	            (points == 64 && exponent >= 2 && exponent <= 8)))
		return -ENOTSUP;
	return transform(data, twiddle, out, exponent, points, 0, true);
}

void dsp_aac_get_stats(struct dsp_aac_stats *out, bool reset) {
	if (!dsp_aac_available()) {
		memset(out, 0, sizeof(*out));
		return;
	}
	hal_mutex_lock(&dsp_codec_lock);
	*out = aac.stats;
	if (reset)
		memset(&aac.stats, 0, sizeof(aac.stats));
	hal_mutex_unlock(&dsp_codec_lock);
}
