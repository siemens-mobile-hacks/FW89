/* SPDX-License-Identifier: MIT */
/* Speex quality-4 interpolation for 2..6 integral phases. */
#include <errno.h>
#include <string.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/dsp.h>

#include "dsp_fir_code.h"
#include "dsp_mp3_code.h"
#include "dsp_sbc_code.h"
#include "dsp_internal.h"
#include "dsp_profile.h"

#define SHARED (FW89_DSP_FIR_SHARED - HAL_DSP_SHARED_DSP)
#define OUT (FW89_DSP_FIR_OUT - HAL_DSP_SHARED_DSP)
#define PHASES 6u
#define TAPS 64u
#define SAMPLES 48u
#define GROUP 384u
/* Round the slice size down to a whole number of phase groups. */
#define MIN_OUTPUT (SAMPLES - PHASES + 1)
#define MAX_SLICES ((GROUP + MIN_OUTPUT - 1) / MIN_OUTPUT)

_Static_assert(FW89_DSP_FIR_FIR_END <= 0x1eb1,
        "FIR must fit in checked program space");
_Static_assert(SHARED >= 0x380 && SHARED + TAPS * PHASES <= 0x560, "load table");
_Static_assert(OUT == SHARED && SHARED + TAPS + GROUP <= 0x560, "codec staging");

static struct {
	bool failed;
	uint32_t epoch;
	unsigned phases;
	int16_t table[TAPS * PHASES];
	struct dsp_fir_stats stats;
} fir;

/* FIR and both SBC programs share P:1E64..1EB0 with the equalizer, the coefficient RAM and, but for
 * the block program, command 57. The codec lock serializes the loaders and all users of the
 * staging area. */
static enum { PROGRAM_NONE, PROGRAM_FIR, PROGRAM_SBC, PROGRAM_BLOCK } program;
static bool sbc_failed;
static uint32_t sbc_epoch;
static unsigned sbc_serial, sbc_owner;
static struct dsp_sbc_stats sbc_stats;
static uint32_t sbc_busy;

_Static_assert(FW89_DSP_SBC_ANALYSIS_END <= 0x1eb1 && FW89_DSP_SBC_CODE >= 0x1e64,
        "SBC between AAC and the synthesis worker");
_Static_assert(FW89_DSP_SBC_SHARED == FW89_DSP_FIR_SHARED &&
               FW89_DSP_SBC_INPUT >= FW89_DSP_SBC_SHARED + 200 &&
               FW89_DSP_SBC_Y == FW89_DSP_SBC_INPUT + 256 &&
               FW89_DSP_SBC_Y + 8 <= HAL_DSP_SHARED_DSP + 0x560, "SBC staging");
_Static_assert(FW89_DSP_SBC_OFFSET == FW89_DSP_FIR_COEFF &&
               FW89_DSP_SBC_OFFSET + 160 == FW89_DSP_SBC_HISTORY &&
               FW89_DSP_SBC_HISTORY + 144 <= 0xf580, "SBC coefficients and filter tails");

#define EQ_COUNT (FW89_DSP_MP3_CORE_EQ_COUNT - HAL_DSP_SHARED_DSP)
_Static_assert(FW89_DSP_SBC_BLOCK_CODE == FW89_DSP_MP3_CORE_EQ_CODE &&
               FW89_DSP_SBC_BLOCK_BLOCK_END <= FW89_DSP_MP3_CORE_WORKER, "block program");
_Static_assert(FW89_DSP_SBC_BLOCK_PCMBUF == HAL_DSP_SHARED_DSP + DSP_PCM_BUFFER &&
               FW89_DSP_SBC_BLOCK_FIRST == FW89_DSP_SBC_SHARED &&
               FW89_DSP_SBC_BLOCK_SPARE >= FW89_DSP_SBC_BLOCK_FIRST + 328 &&
               FW89_DSP_SBC_BLOCK_SPARE < FW89_DSP_SBC_BLOCK_Y &&
               FW89_DSP_SBC_BLOCK_Y + 8 <= HAL_DSP_SHARED_DSP + 0x560, "block staging");
_Static_assert(FW89_DSP_SBC_BLOCK_LEFT < 0xf580, "block coefficients, history and parameters");

/* The local PCM worker calls the EQ asynchronously, outside the codec lock. */
static bool eq_active(void) {
	uint16_t count = 0;
	if (dsp_pcm_direct_active())
		hal_dsp_shared_read(EQ_COUNT, &count, 1);
	return count != 0;
}

void dsp_filter_invalidate(void) {
	program = PROGRAM_NONE;
	sbc_owner = 0;
	fir.phases = 0;
}

void dsp_fir_reset(void) {
	dsp_filter_invalidate();
	sbc_failed = fir.failed = false;
}

static bool available(uint32_t epoch) {
	bool claimed;
	return dsp_xram_epoch(&claimed) == epoch && !claimed;
}

static int prepare(const int16_t *taps, unsigned phases, uint32_t epoch) {
	if (program != PROGRAM_FIR) {
		program = PROGRAM_NONE;
		for (unsigned i = 0; i < FW89_DSP_FIR_RECORDS; i++) {
			const struct fw89_dsp_record *r = &fw89_dsp_fir_records[i];
			int ret = dsp_write_prog(r->address, r->data, r->words);
			if (ret < 0)
				return ret;
		}
		program = PROGRAM_FIR;
	}
	size_t words = TAPS * phases;
	if (epoch == fir.epoch && phases == fir.phases &&
	        !memcmp(taps, fir.table, words * sizeof(*taps)))
		return 0;
	if (!available(epoch) || !dsp_staging_enter())
		return -ENOTSUP;
	const uint16_t params[] = {SHARED, FW89_DSP_FIR_COEFF, words};
	fir.phases = 0;
	DSP_TRANSFER(
	        DSP_CMD_WRITE_DSP, false, hal_dsp_shared_write(SHARED, (const uint16_t *)taps, words));
	int ret = dsp_pipe_command(DSP_PIPE_CONFIG, DSP_CMD_WRITE_DSP, params, 3, NULL, 0, NULL);
	dsp_staging_leave();
	if (ret == 0) {
		memcpy(fir.table, taps, words * sizeof(*taps));
		fir.epoch = epoch;
		fir.phases = phases;
	}
	return ret;
}

static int slice(const int16_t *in, unsigned n, int16_t *out, unsigned stride) {
	unsigned samples = n * fir.phases;
	/* The DSP writes complete phase groups moving forward. At group i,
	 * its last output is phases*(i+1)-1 <= offset+i. That input has
	 * just been consumed, so no future input or history is overwritten. */
	unsigned offset = samples - n;
	uint16_t params[MAX_SLICES * 4];
	unsigned count = 0;
	for (unsigned i = 0; i < n;) {
		unsigned take = n - i;
		if (take > SAMPLES / fir.phases)
			take = SAMPLES / fir.phases;
		params[4 * count + 0] = FW89_DSP_FIR_COEFF + TAPS * fir.phases;
		params[4 * count + 1] = FW89_DSP_FIR_OUT + (i + take) * fir.phases;
		params[4 * count + 2] = FW89_DSP_FIR_OUT + i * fir.phases;
		params[4 * count + 3] = FW89_DSP_FIR_SHARED + offset + i;
		count++;
		i += take;
	}
	if (!available(fir.epoch) || !dsp_staging_enter())
		return -ENOTSUP;
	DSP_TRANSFER(DSP_CMD_FIR, false,
	        hal_dsp_shared_write(SHARED + offset, (const uint16_t *)in, n + TAPS - 1));
	int ret = dsp_codec_group(DSP_CMD_FIR, params, 4, count);
	if (!ret)
		DSP_TRANSFER(DSP_CMD_FIR, true,
		        hal_dsp_shared_read_stride(OUT, (uint16_t *)out, samples, stride));
	dsp_staging_leave();
	if (ret < 0)
		return ret;
	if (!available(fir.epoch))
		return -ENOTSUP;
	fir.stats.slices += count;
	fir.stats.samples += samples;
	return 0;
}

unsigned dsp_fir_upsample(const int16_t *taps, unsigned phases, const int16_t *in,
        unsigned count, int16_t *out, unsigned stride) {
	if (!dsp_codecs_ready() || phases < 2 || phases > PHASES || !count)
		return 0;
	hal_mutex_lock(&dsp_codec_lock);
	uint64_t start = hal_time_us();
	unsigned done = 0;
	bool claimed;
	uint32_t epoch = dsp_xram_epoch(&claimed);
	dsp_codecs_sync();
	int ret = claimed || fir.failed || eq_active() ? -ENOTSUP : dsp_power_hold();
	if (!ret) {
		dsp_codecs_sync();
		ret = prepare(taps, phases, epoch);
		while (!ret && done < count) {
			unsigned n = count - done;
			if (n > GROUP / phases)
				n = GROUP / phases;
			ret = slice(in + done, n, out + done * phases * stride, stride);
			if (!ret)
				done += n;
		}
		if (ret < 0 && ret != -ENOTSUP && ret != -EBUSY) {
			fir.failed = true;
			fir.stats.errors++;
			hal_log(HAL_LOG_WARN, "dsp: FIR disabled after error %d", ret);
		}
		dsp_power_release();
	}
	if (ret < 0)
		fir.stats.fallback++;
	fir.stats.busy_us += hal_time_us() - start;
	hal_mutex_unlock(&dsp_codec_lock);
	return done;
}

/* id's records in place of the program that is there. The history in the DSP is gone then. */
static int load_sbc(unsigned id, const struct fw89_dsp_record *r, unsigned count, uint32_t epoch) {
	dsp_filter_invalidate();
	for (; count; count--, r++) {
		int ret;
		if (!r->kind) {
			ret = dsp_write_prog(r->address, r->data, r->words);
		} else {
			if (!available(epoch) || !dsp_staging_enter())
				return -ENOTSUP;
			const uint16_t params[] = {SHARED, r->address, r->words};
			hal_dsp_shared_write(SHARED, r->data, r->words);
			ret = dsp_pipe_command(DSP_PIPE_CONFIG, DSP_CMD_WRITE_DSP, params, 3, NULL, 0, NULL);
			dsp_staging_leave();
		}
		if (ret < 0)
			return ret;
	}
	sbc_epoch = epoch;
	program = id;
	return 0;
}

static unsigned next_serial(void) {
	if (!++sbc_serial)
		++sbc_serial;
	return sbc_serial;
}

/* disable: no analysis until the DSP restarts, after an error of a command or a load. */
static void sbc_result(int ret, unsigned frames, uint64_t start, bool disable) {
	if (ret < 0 && ret != -ENOTSUP && ret != -EBUSY) {
		sbc_failed = disable;
		sbc_stats.errors++;
		hal_log(HAL_LOG_WARN, "dsp: SBC %s %d", disable ? "disabled after error" : "error", ret);
	}
	if (ret)
		sbc_stats.fallback += frames;
	else
		sbc_stats.frames += frames;
	uint32_t elapsed = hal_time_us() - start;
	sbc_stats.elapsed_us += elapsed;
	if (elapsed > sbc_stats.max_us)
		sbc_stats.max_us = elapsed;
}

bool dsp_sbc_analyze(const int16_t *pcm, const int16_t *history,
                     int16_t *bands, unsigned *cookie) {
	unsigned previous = *cookie;
	*cookie = 0;
	if (!dsp_codecs_ready())
		return false;
	uint64_t start = hal_time_us();
	/* This is the controller thread. Waiting for synthesis here also
	 * blocks UART receive, credit processing and headset controls. */
	if (!hal_mutex_timedlock(&dsp_codec_lock, 0)) {
		hal_irqstate_t irq = hal_irq_save();
		sbc_busy++;
		hal_irq_restore(irq);
		return false;
	}
	dsp_codecs_sync();
	bool claimed;
	uint32_t epoch = dsp_xram_epoch(&claimed);
	int ret = claimed || sbc_failed || eq_active() ? -ENOTSUP : dsp_power_hold();
	if (!ret) {
		dsp_codecs_sync();
		if (program != PROGRAM_SBC || sbc_epoch != epoch)
			ret = load_sbc(PROGRAM_SBC, fw89_dsp_sbc_records, FW89_DSP_SBC_RECORDS, epoch);
		if (!ret && (!available(epoch) || !dsp_staging_enter()))
			ret = -ENOTSUP;
		if (!ret) {
			const uint16_t base = FW89_DSP_SBC_SHARED;
			const uint16_t tail = FW89_DSP_SBC_HISTORY;
			const uint16_t src = FW89_DSP_SBC_INPUT;
			bool resume = previous && previous == sbc_owner;
			sbc_owner = 0;
			/* The left channel finishes before the right overwrites its
			 * saved tail. The right input is consumed ahead of each store:
			 * destination base+200, source base+217 with stride two. */
			const uint16_t params[] = {
			        src, base + 72, resume ? tail : base, base, base,
			        src + 128, base + 136, base + 128, tail, base + 64,
			        src + 1, base + 200, resume ? tail + 72 : base + 128, base + 128, base + 128,
			        src + 129, base + 264, base + 256, tail + 72, base + 192};
			hal_dsp_shared_write(src - HAL_DSP_SHARED_DSP, (const uint16_t *)pcm, 256);
			if (resume) {
				ret = dsp_codec_group(DSP_CMD_FIR, params, 5, 4);
			} else {
				for (unsigned c = 0; c < 2 && !ret; c++) {
					uint16_t seed[72];
					for (unsigned i = 0; i < 72; i++)
						seed[i] = history ? history[2 * i + c] : 0;
					hal_dsp_shared_write(SHARED + 128 * c, seed, 72);
					ret = dsp_codec_group(DSP_CMD_FIR, params + 10 * c, 5, 2);
				}
			}
			if (!ret)
				hal_dsp_shared_read(SHARED, (uint16_t *)bands, 256);
			dsp_staging_leave();
			if (!available(epoch))
				ret = -ENOTSUP;
			if (!ret && resume)
				sbc_stats.reused++;
		}
		dsp_power_release();
	}
	if (!ret)
		*cookie = sbc_owner = next_serial();
	sbc_result(ret, 1, start, true);
	hal_mutex_unlock(&dsp_codec_lock);
	return !ret;
}

int dsp_sbc_block(unsigned frames, int (*request)(void *), void *arg, int16_t *bands,
        unsigned *cookie) {
	unsigned previous = *cookie;
	*cookie = 0;
	if (!dsp_codecs_ready() || !frames || frames > 2)
		return -ENOTSUP;
	uint64_t start = hal_time_us();
	hal_mutex_lock(&dsp_codec_lock);
	dsp_codecs_sync();
	bool claimed;
	uint32_t epoch = dsp_xram_epoch(&claimed);
	bool asked = false;
	int ret = claimed || sbc_failed || eq_active() ? -ENOTSUP : dsp_power_hold();
	if (!ret) {
		dsp_codecs_sync();
		bool resume = program == PROGRAM_BLOCK && sbc_epoch == epoch && previous &&
		              previous == sbc_owner;
		if (!resume)
			ret = load_sbc(PROGRAM_BLOCK, fw89_dsp_sbc_block_records,
			        FW89_DSP_SBC_BLOCK_RECORDS, epoch);
		sbc_owner = 0;
		if (!ret && (!available(epoch) || !dsp_staging_enter()))
			ret = -ENOTSUP;
		if (!ret) {
			hal_dsp_shared_set(EQ_COUNT, (uint16_t)(4 * frames));
			asked = true;
			ret = request(arg);
			hal_dsp_shared_set(EQ_COUNT, 0);
			if (!ret)
				hal_dsp_shared_read(SHARED, (uint16_t *)bands, 256);
			if (!ret && frames == 2)
				hal_dsp_shared_read(DSP_PCM_BUFFER, (uint16_t *)bands + 256, 256);
			dsp_staging_leave();
			if (!available(epoch))
				ret = -ENOTSUP;
			if (!ret && resume)
				sbc_stats.reused += frames;
		}
		dsp_power_release();
	}
	if (!ret)
		*cookie = sbc_owner = next_serial();
	sbc_result(ret, frames, start, !asked);
	hal_mutex_unlock(&dsp_codec_lock);
	return ret;
}

void dsp_sbc_get_stats(struct dsp_sbc_stats *out) {
	if (!dsp_codecs_ready()) {
		memset(out, 0, sizeof(*out));
		return;
	}
	hal_mutex_lock(&dsp_codec_lock);
	*out = sbc_stats;
	hal_irqstate_t irq = hal_irq_save();
	out->busy = sbc_busy;
	hal_irq_restore(irq);
	out->fallback += out->busy;
	hal_mutex_unlock(&dsp_codec_lock);
}

void dsp_fir_get_stats(struct dsp_fir_stats *out) {
	if (!dsp_codecs_ready()) {
		memset(out, 0, sizeof(*out));
		return;
	}
	hal_mutex_lock(&dsp_codec_lock);
	*out = fir.stats;
	hal_mutex_unlock(&dsp_codec_lock);
}
