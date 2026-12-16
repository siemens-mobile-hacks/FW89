/* SPDX-License-Identifier: MIT */
/* AAC IMDCT pre-rotation (doc/aac-dsp.md). The output is PacketVideo scratch.
 * On any failure the caller still has the untouched 1024 input coefficients. */
#include <errno.h>
#include <string.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/dsp.h>

#include "dsp_aac_code.h"
#include "dsp_internal.h"
#include "dsp_mp3_code.h"

#define SHARED (FW89_DSP_AAC_SHARED - HAL_DSP_SHARED_DSP)
#define PAIRS  80u
#define N      512u

_Static_assert(FW89_DSP_AAC_CODE >= FW89_DSP_MP3_MP3_END && FW89_DSP_AAC_AAC_END <= 0x1eb0,
        "AAC must fit in the checked program range after MP3");
_Static_assert(SHARED >= 0x380 && SHARED + PAIRS * 6 <= 0x560, "codec staging words");
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "low word first");

static struct {
	bool loaded;
	bool failed;
	uint32_t words[PAIRS * 3];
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

static int rotate(const int32_t *data, const int32_t *twiddle, int32_t *out, int shift) {
	for (unsigned i = 0; i < N; i += PAIRS) {
		unsigned n = N - i > PAIRS ? PAIRS : N - i;
		const uint16_t params[] = {n, FW89_DSP_AAC_SHARED + 4 * n};

		/* PacketVideo pairs ascending even and
		 * descending odd coefficients, then one packed twiddle per pair. */
		for (unsigned j = 0; j < n; j++) {
			unsigned k = 2 * (i + j);
			aac.words[2 * j] = normalize(data[k], shift);
			aac.words[2 * j + 1] = normalize(data[2 * N - 1 - k], shift);
			if (aac.words[2 * j] == 0x80000000u)
				return -ENOTSUP; /* the ARM negates x in 32 bits */
		}
		memcpy(aac.words + 2 * n, twiddle + i, n * sizeof(*twiddle));
		if (!dsp_staging_enter())
			return -ENOTSUP;
		hal_dsp_shared_write(SHARED, (const uint16_t *)(const void *)aac.words, 6 * n);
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
			hal_dsp_shared_read(SHARED, (uint16_t *)(void *)(out + 2 * i), 4 * n);
		dsp_staging_leave();
		if (ret < 0)
			return ret;
		aac.stats.slices++;
	}
	return 0;
}

int dsp_aac_rotate(const int32_t *data, const int32_t *twiddle, int32_t *out, int shift) {
	if (!dsp_aac_available() || shift < -1 || shift > 30)
		return -ENOTSUP;
	hal_mutex_lock(&dsp_codec_lock);
	uint64_t start = hal_time_us();
	bool claimed;
	dsp_xram_epoch(&claimed); /* defer to a traffic channel */
	int ret = claimed ? -ENOTSUP : dsp_power_hold();
	if (ret == 0) {
		ret = load();
		if (!ret)
			ret = rotate(data, twiddle, out, shift);
		if (ret < 0 && ret != -ENOTSUP && ret != -EBUSY && ret != -ENODEV) {
			aac.failed = true;
			aac.stats.errors++;
			hal_log(HAL_LOG_WARN, "dsp: AAC rotation off after error %d", ret);
		}
		dsp_power_release();
	}
	if (ret < 0)
		aac.stats.fallback++;
	else
		aac.stats.rotations++;
	aac.stats.busy_us += hal_time_us() - start;
	hal_mutex_unlock(&dsp_codec_lock);
	return ret;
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
