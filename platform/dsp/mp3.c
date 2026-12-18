/* SPDX-License-Identifier: MIT */
/*
 * MP3 synthesis jobs on the DSP (doc/mp3-dsp.md). The decoder sends a granule after Huffman
 * decoding; a worker the stock idle loop calls (doc/hw/dsp-boot.md fact 26) runs it with
 * interrupts enabled and raises INT_TOMCU2; the thread sleeps meanwhile and reads the PCM back,
 * or, for direct output (pcm.c), has the worker append part of it to the DSP's FIFO.
 */
#include <errno.h>
#include <string.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/dsp.h>

#include "dsp_fir_code.h"
#include "dsp_internal.h"
#include "dsp_mp3_code.h"
#include "dsp_profile.h"

#define SHARED      0x380u
#define STAGE_WORDS 0x1e0u
#define JOB         FW89_DSP_MP3_CORE_JOB
#define JOB_RESET   1u
#define JOB_TIMEOUT_MS 100u

_Static_assert(FW89_DSP_FIR_CODE >= FW89_DSP_MP3_CORE_OVERLAY_END,
        "FIR lies after the codec overlay");
_Static_assert(FW89_DSP_MP3_CORE_WORKER >= FW89_DSP_FIR_FIR_END &&
                       FW89_DSP_MP3_CORE_WORKER_END <= 0x1fc0,
        "the worker fits between FIR and the command table");
_Static_assert(FW89_DSP_MP3_CORE_SYNTH >= 0x1a5e &&
                       FW89_DSP_MP3_CORE_SYNTH_END <= FW89_DSP_MP3_CORE_OVERLAY_END,
        "the job program fits the codec overlay");
_Static_assert(FW89_DSP_MP3_CORE_OV0 >= 0x0a00 && FW89_DSP_MP3_CORE_SCRATCH_END <= 0x2a60 &&
                       FW89_DSP_MP3_CORE_X0 >= 0x30e3 && FW89_DSP_MP3_CORE_X_END <= 0x3aca,
        "state and scratch in the free XRAM of doc/hw/dsp-memory-map.md");
_Static_assert(FW89_DSP_MP3_CORE_P43 >= 0x62ed && FW89_DSP_MP3_CORE_CONTROL_END <= 0x6788 &&
                       JOB >= 0x681f && FW89_DSP_MP3_CORE_JOB_END <= 0x738c,
        "tables, control and job in XRAM no other code uses");
_Static_assert(FW89_DSP_MP3_CORE_FIFO_A >= FW89_DSP_MP3_CORE_SCRATCH_END &&
                       FW89_DSP_MP3_CORE_FIFO_A + FW89_DSP_MP3_CORE_FIFO_A_WORDS <= 0x2a60 &&
                       FW89_DSP_MP3_CORE_FIFO_B >= FW89_DSP_MP3_CORE_JOB_END &&
                       FW89_DSP_MP3_CORE_FIFO_END <= 0x738c &&
                       FW89_DSP_MP3_CORE_FIFO_END - FW89_DSP_MP3_CORE_FIFO_B +
                                       FW89_DSP_MP3_CORE_FIFO_A_WORDS ==
                               FW89_DSP_MP3_CORE_FIFO_WORDS,
        "the FIFO in free XRAM (doc/hw/dsp-memory-map.md fact 25)");
_Static_assert(FW89_DSP_MP3_CORE_PENDING == FW89_DSP_MP3_CORE_FROM + 2,
        "FROM, COUNT and PENDING go in one transfer");
_Static_assert(FW89_DSP_MP3_CORE_WIN >= 0xf580 && FW89_DSP_MP3_CORE_YRAM_END <= 0xfa00,
        "tables in the checked YRAM");

/* The stock words the hook replaces: the start code's last instruction and the idle loop's
 * first nop (doc/hw/dsp-boot.md fact 26). */
static const uint16_t stock_idle[3] = {0xd4bc, 0xde92, 0x0000};

static struct {
	bool loaded; /* worker and hook since the last boot */
	bool tables;
	bool state; /* the DSP holds owner's overlap and filter rows */
	bool failed;
	uint32_t epoch;
	unsigned owner;
	unsigned serial;
	struct dsp_mp3_stats stats;
} mp3;

bool dsp_mp3_available(void) {
	return dsp_codecs_ready() && (!mp3.failed || dsp_codecs_stale());
}

/* Under the codec lock, or with the power lock and no users at a DSP boot. */
void dsp_mp3_invalidate(bool reset) {
	mp3.state = false;
	if (reset)
		mp3.loaded = mp3.tables = mp3.failed = false;
}

static bool available(void) {
	bool claimed;
	return dsp_xram_epoch(&claimed) == mp3.epoch && !claimed;
}

/* A command rejected (-EIO, doc/mp3-dsp.md "Rejected commands") is sent again; a write only if the
 * DSP's words don't already hold what it wrote. Inside the staging words, which hold WORDS. */
static int command(uint16_t id, const uint16_t *params, uint16_t at, const uint16_t *words,
        uint16_t chunk) {
	static uint16_t check[STAGE_WORDS];
	int ret = dsp_pipe_command(DSP_PIPE_CONFIG, id, params, 3, NULL, 0, NULL);

	for (unsigned tries = 0; tries < 2 && ret == -EIO; tries++) {
		mp3.stats.retries++;
		if (words) {
			const uint16_t back[] = {at, SHARED, chunk};
			if (dsp_pipe_command(DSP_PIPE_CONFIG, DSP_CMD_READ_DSP, back, 3, NULL, 0, NULL) == 0) {
				hal_dsp_shared_read(SHARED, check, chunk);
				if (!memcmp(check, words, chunk * sizeof(*words)))
					return 0;
			}
			hal_dsp_shared_write(SHARED, words, chunk);
		}
		ret = dsp_pipe_command(DSP_PIPE_CONFIG, id, params, 3, NULL, 0, NULL);
	}
	return ret;
}

static int transfer(uint16_t id, uint16_t address, uint16_t *words, unsigned n) {
	for (unsigned done = 0; done < n;) {
		uint16_t chunk = (uint16_t)(n - done < STAGE_WORDS ? n - done : STAGE_WORDS);
		bool write = id != DSP_CMD_READ_DSP && id != DSP_CMD_READ_PROG;
		uint16_t at = (uint16_t)(address + done);
		const uint16_t params[] = {write ? SHARED : at, write ? at : SHARED, chunk};
		/* The claim also covers the packet mode's writes into the coefficients, the job, its
		 * PCM and the FIFO (doc/hw/dsp-memory-map.md fact 38). */
		if (!available() || !dsp_staging_enter())
			return -ENOTSUP;
		if (write)
			DSP_TRANSFER(id, false, hal_dsp_shared_write(SHARED, words + done, chunk));
		int ret = command(id, params, at, write && id == DSP_CMD_WRITE_DSP ? words + done : NULL,
		        chunk);
		if (!ret && !write)
			DSP_TRANSFER(id, true, hal_dsp_shared_read(SHARED, words + done, chunk));
		dsp_staging_leave();
		if (ret < 0)
			return ret;
		mp3.stats.slices++;
		done += chunk;
	}
	return 0;
}

/* The worker, then the hook: its branch over the start code's words, its call last. Only over
 * the stock words; a stream with other words there keeps MP3 on the ARM. */
static int install(void) {
	const struct fw89_dsp_record *hook = &fw89_dsp_mp3_hook_records[0];
	uint16_t words[3];
	_Static_assert(FW89_DSP_MP3_HOOK_RECORDS == 1 && FW89_DSP_MP3_CORE_HOOK == 0x00c4,
	        "one hook record over P:00C4-00C6");

	for (unsigned i = 0; i < FW89_DSP_MP3_CORE_RECORDS; i++) {
		const struct fw89_dsp_record *r = &fw89_dsp_mp3_core_records[i];
		int ret = dsp_write_prog(r->address, r->data, r->words);
		if (ret < 0)
			return ret;
	}
	int ret = transfer(DSP_CMD_READ_PROG, hook->address, words, 3);
	if (ret < 0)
		return ret;
	if (!memcmp(words, hook->data, sizeof(words)))
		return 0;
	if (memcmp(words, stock_idle, sizeof(words))) {
		hal_log(HAL_LOG_WARN, "dsp: MP3 idle hook: P:00C4 holds %04x %04x %04x", words[0],
		        words[1], words[2]);
		return -ENODEV;
	}
	ret = dsp_write_prog(hook->address, hook->data, 2);
	if (!ret)
		ret = dsp_write_prog(hook->address + 2, hook->data + 2, 1);
	return ret;
}

static int prepare(uint32_t epoch) {
	if (mp3.epoch != epoch) {
		/* A traffic channel may have written the state (doc/hw/dsp-memory-map.md fact 26). */
		mp3.tables = mp3.state = false;
		mp3.epoch = epoch;
	}
	if (!mp3.loaded) {
		int ret = install();
		if (ret < 0)
			return ret;
		mp3.loaded = true;
	}
	if (!dsp_overlay_resident(DSP_OVERLAY_MP3)) {
		dsp_overlay_replace(DSP_OVERLAY_NONE);
		mp3.state = false;
		for (unsigned i = 0; i < FW89_DSP_MP3_SYNTH_RECORDS; i++) {
			const struct fw89_dsp_record *r = &fw89_dsp_mp3_synth_records[i];
			int ret = dsp_write_prog(r->address, r->data, r->words);
			if (ret < 0)
				return ret;
		}
		dsp_overlay_replace(DSP_OVERLAY_MP3);
	}
	if (!mp3.tables) {
		mp3.state = false;
		for (unsigned i = 0; i < FW89_DSP_MP3_TABLES_RECORDS; i++) {
			const struct fw89_dsp_record *r = &fw89_dsp_mp3_tables_records[i];
			int ret = transfer(DSP_CMD_WRITE_DSP, r->address, (uint16_t *)r->data, r->words);
			if (ret < 0)
				return ret;
		}
		mp3.tables = true;
	}
	return 0;
}

/* Writes FROM, COUNT and PENDING. A rejected write is sent again only if the job isn't armed:
 * PENDING still holds it, or it has run and its completion is posted. Running it twice would
 * append its frames twice. */
static int arm(const uint16_t *control) {
	const uint16_t params[] = {SHARED, FW89_DSP_MP3_CORE_FROM, 3};
	uint16_t pending;
	int ret = -EIO;

	for (unsigned tries = 0; tries < 3 && ret == -EIO; tries++) {
		if (tries) {
			mp3.stats.retries++;
			ret = transfer(DSP_CMD_READ_DSP, FW89_DSP_MP3_CORE_PENDING, &pending, 1);
			if (ret < 0 && ret != -EIO)
				return ret;
			if (!ret && pending == control[2])
				return 0;
			if (hal_sem_timedwait(&dsp_codec_done, 2)) {
				hal_sem_post(&dsp_codec_done);
				return 0;
			}
		}
		if (!available() || !dsp_staging_enter())
			return -ENOTSUP;
		hal_dsp_shared_write(SHARED, control, 3);
		ret = dsp_pipe_command(DSP_PIPE_CONFIG, DSP_CMD_WRITE_DSP, params, 3, NULL, 0, NULL);
		dsp_staging_leave();
	}
	if (!ret)
		mp3.stats.slices++;
	return ret;
}

/* job NULL: count zeros, without a job. pcm NULL: the PCM stays on the DSP. */
static int run(uint16_t *job, size_t words, uint16_t from, uint16_t count, int16_t *pcm,
        size_t samples) {
	uint16_t control[3] = {from, count, job ? FW89_DSP_MP3_CORE_MAGIC : FW89_DSP_MP3_CORE_SILENCE};
	uint16_t pending;
	int ret = job ? transfer(DSP_CMD_WRITE_DSP, JOB, job, (unsigned)words) : 0;
	if (ret < 0)
		return ret;
	while (hal_sem_timedwait(&dsp_codec_done, 0))
		; /* a late completion of another codec's command */
	uint64_t start = hal_time_us();
	ret = arm(control);
	if (ret < 0)
		return ret;
	bool done = hal_sem_timedwait(&dsp_codec_done, JOB_TIMEOUT_MS);
	ret = transfer(DSP_CMD_READ_DSP, FW89_DSP_MP3_CORE_PENDING, &pending, 1);
	uint32_t us = (uint32_t)(hal_time_us() - start);
	mp3.stats.wait_us += us;
	if (us > mp3.stats.max_slice_us)
		mp3.stats.max_slice_us = us;
	if (ret < 0)
		return ret;
	if (!done || pending) {
		/* Never leave a job armed for an overlay that may change. */
		pending = 0;
		transfer(DSP_CMD_WRITE_DSP, FW89_DSP_MP3_CORE_PENDING, &pending, 1);
		return -ETIMEDOUT;
	}
	if (!pcm)
		return 0;
	mp3.stats.readback++;
	return transfer(DSP_CMD_READ_DSP, JOB, (uint16_t *)pcm, (unsigned)samples);
}

static int granule(uint16_t *job, size_t words, int16_t *pcm, size_t samples, unsigned from,
        unsigned count, unsigned *cookie) {
	if (!dsp_mp3_available() || words > FW89_DSP_MP3_CORE_JOB_END - JOB ||
	        samples > FW89_DSP_MP3_CORE_JOB_END - JOB || from + count > FW89_DSP_MP3_CORE_JOB_END - JOB)
		return -ENOTSUP;
	hal_mutex_lock(&dsp_codec_lock);
	uint64_t start = hal_time_us();
	bool claimed;
	uint32_t epoch = dsp_xram_epoch(&claimed);
	int ret = claimed ? -ENOTSUP : dsp_power_hold();
	if (ret == 0) {
		dsp_codecs_sync();
		ret = prepare(epoch);
		if (!ret && !job) {
			ret = run(NULL, 0, 0, (uint16_t)count, NULL, 0);
		} else if (!ret) {
			bool fresh = !mp3.state || !*cookie || *cookie != mp3.owner;
			if (fresh) {
				job[0] |= JOB_RESET;
				mp3.state = false;
			}
			ret = run(job, words, (uint16_t)from, (uint16_t)count, pcm, samples);
			if (!ret) {
				if (fresh) {
					if (!++mp3.serial)
						++mp3.serial;
					mp3.owner = mp3.serial;
				}
				*cookie = mp3.owner;
				mp3.state = true;
			} else {
				mp3.state = false;
			}
		}
		if (ret == -EIO) {
			/* Rejected after the retries: this granule only, the next starts afresh. */
			mp3.stats.errors++;
			hal_log(HAL_LOG_WARN, "dsp: MP3 command rejected, granule on the ARM");
		} else if (ret < 0 && ret != -ENOTSUP && ret != -EBUSY) {
			mp3.failed = true;
			mp3.stats.errors++;
			hal_log(HAL_LOG_WARN, "dsp: MP3 synthesis off after error %d", ret);
		}
		dsp_power_release();
	}
	if (ret < 0)
		mp3.stats.fallback++;
	else if (job)
		mp3.stats.granules++;
	mp3.stats.busy_us += hal_time_us() - start;
	hal_mutex_unlock(&dsp_codec_lock);
	return ret;
}

int dsp_mp3_granule(uint16_t *job, size_t words, int16_t *pcm, size_t samples, unsigned *cookie) {
	if (!job)
		return dsp_mp3_direct_ready() ? 0 : -ENOTSUP;
	return granule(job, words, pcm, samples, 0, 0, cookie);
}

int dsp_mp3_direct_job(uint16_t *job, size_t words, unsigned from, unsigned count,
        unsigned *cookie) {
	int ret = granule(job, words, NULL, 0, from, count, cookie);
	if (!ret && job) {
		hal_mutex_lock(&dsp_codec_lock);
		mp3.stats.direct++;
		hal_mutex_unlock(&dsp_codec_lock);
	}
	return ret;
}

bool dsp_mp3_direct_ready(void) {
	bool claimed;

	dsp_xram_epoch(&claimed);
	return dsp_mp3_available() && !claimed && !dsp_staging_claimed();
}

int dsp_mp3_direct_poke(void) {
	uint16_t pending;

	hal_mutex_lock(&dsp_codec_lock);
	int ret = dsp_power_hold();
	if (ret == 0) {
		dsp_codecs_sync();
		ret = transfer(DSP_CMD_READ_DSP, FW89_DSP_MP3_CORE_PENDING, &pending, 1);
		dsp_power_release();
	}
	hal_mutex_unlock(&dsp_codec_lock);
	return ret;
}

/* The FIFO empty, its channels and the gain the first block starts at. */
int dsp_mp3_direct_begin(unsigned channels, uint16_t gain) {
	uint16_t control[4] = {0, 0, (uint16_t)channels, gain};
	_Static_assert(FW89_DSP_MP3_CORE_CUR == FW89_DSP_MP3_CORE_WR + 3, "WR, RD, NCH, CUR");

	if (!dsp_mp3_available())
		return -ENOTSUP;
	hal_mutex_lock(&dsp_codec_lock);
	bool claimed;
	uint32_t epoch = dsp_xram_epoch(&claimed);
	int ret = claimed ? -ENOTSUP : dsp_power_hold();
	if (ret == 0) {
		dsp_codecs_sync();
		ret = prepare(epoch);
		if (!ret)
			ret = transfer(DSP_CMD_WRITE_DSP, FW89_DSP_MP3_CORE_WR, control, 4);
		dsp_power_release();
	}
	hal_mutex_unlock(&dsp_codec_lock);
	return ret;
}

void dsp_mp3_get_stats(struct dsp_mp3_stats *out, bool reset) {
	if (!dsp_codecs_ready()) {
		memset(out, 0, sizeof(*out));
		return;
	}
	hal_mutex_lock(&dsp_codec_lock);
	*out = mp3.stats;
	if (reset)
		memset(&mp3.stats, 0, sizeof(mp3.stats));
	hal_mutex_unlock(&dsp_codec_lock);
}
