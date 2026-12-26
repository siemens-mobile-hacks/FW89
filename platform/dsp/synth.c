/* SPDX-License-Identifier: MIT */
/*
 * MP3 and AAC-LC synthesis jobs on the DSP (doc/mp3-dsp.md, doc/aac-dsp.md). The decoder sends a
 * granule or a frame's channel element after Huffman decoding; a worker the stock idle loop calls
 * (doc/hw/dsp-boot.md fact 26) runs it with interrupts enabled and raises INT_TOMCU2; the thread
 * sleeps meanwhile and reads the PCM back, or, for direct output (pcm.c), has the worker append
 * part of it to the DSP's FIFO. One codec's program and tables are loaded at a time.
 */
#include <errno.h>
#include <string.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/dsp.h>

#include "dsp_aac_code.h"
#include "dsp_fir_code.h"
#include "dsp_internal.h"
#include "dsp_mp3_code.h"
#include "dsp_sbc_code.h"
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
_Static_assert(FW89_DSP_AAC_SYNTH == FW89_DSP_MP3_CORE_SYNTH &&
                       FW89_DSP_AAC_SYNTH_END <= FW89_DSP_MP3_CORE_EQ_CODE,
        "the AAC job program fits the codec overlay");
_Static_assert(FW89_DSP_AAC_JOB == JOB && FW89_DSP_AAC_JOB_END <= FW89_DSP_MP3_CORE_JOB_END &&
                       FW89_DSP_AAC_MAGIC == FW89_DSP_MP3_CORE_MAGIC,
        "the AAC job where the worker takes it");
_Static_assert(FW89_DSP_AAC_TABLES_END <= FW89_DSP_MP3_CORE_FIFO_A &&
                       FW89_DSP_AAC_OV0 >= 0x0a00 && FW89_DSP_AAC_VARS_END <= FW89_DSP_MP3_CORE_FROM,
        "AAC's state, tables and scratch clear of the FIFO and the control words");

/* The stock words the hook replaces: the start code's last instruction and the idle loop's
 * first nop (doc/hw/dsp-boot.md fact 26). */
static const uint16_t stock_idle[3] = {0xd4bc, 0xde92, 0x0000};

struct codec {
	const char *name;
	enum dsp_overlay overlay;
	const struct fw89_dsp_record *program, *tables;
	unsigned programs, n_tables;
	unsigned job_words; /* the job area it takes, PCM included */
	bool failed;
	unsigned timeouts; /* Across DSP restarts, cleared by a successful synthesis job. */
	struct dsp_synth_stats stats;
};

static struct codec codecs[] = {
	[DSP_SYNTH_MP3] = {"MP3", DSP_OVERLAY_MP3, fw89_dsp_mp3_synth_records,
	        fw89_dsp_mp3_tables_records, FW89_DSP_MP3_SYNTH_RECORDS, FW89_DSP_MP3_TABLES_RECORDS,
	        FW89_DSP_MP3_CORE_JOB_END - JOB},
	[DSP_SYNTH_AAC] = {"AAC", DSP_OVERLAY_AAC, fw89_dsp_aac_synth_records,
	        fw89_dsp_aac_tables_records, FW89_DSP_AAC_SYNTH_RECORDS, FW89_DSP_AAC_TABLES_RECORDS,
	        FW89_DSP_AAC_JOB_END - JOB},
};

#define NO_TABLES DSP_SYNTHS

static struct {
	bool counted;
	uint16_t completed;
	bool loaded; /* worker and hook since the last boot */
	enum dsp_synth tables; /* whose tables the DSP holds, NO_TABLES */
	bool state; /* the DSP holds owner's overlap (and MP3's filter rows) */
	uint32_t epoch;
	unsigned owner;
	unsigned serial;
} jobs = {.tables = NO_TABLES};

/* The codec of the job going on, whose stats count the commands. Codec lock. */
static struct codec *cur = &codecs[DSP_SYNTH_MP3];

bool dsp_synth_available(enum dsp_synth c) {
	return dsp_codecs_ready() && codecs[c].timeouts < 2 &&
	       (!codecs[c].failed || dsp_codecs_stale());
}

/* Under the codec lock, or with the power lock and no users at a DSP boot. FLAC's XRAM holds
 * AAC's tables (doc/hw/dsp-memory-map.md fact 39). */
void dsp_synth_invalidate(bool reset) {
	jobs.state = false;
	/* FLAC predictor scratch also overlaps the high P43 extension. */
	jobs.tables = NO_TABLES;
	if (reset) {
		jobs.loaded = false;
		jobs.counted = false;
		for (unsigned i = 0; i < DSP_SYNTHS; i++)
			codecs[i].failed = false;
	}
}

static bool available(void) {
	bool claimed;
	return dsp_xram_epoch(&claimed) == jobs.epoch && !claimed;
}

/* A command rejected (-EIO, doc/mp3-dsp.md "Rejected commands") is sent again; a write only if the
 * DSP's words don't already hold what it wrote. Inside the staging words, which hold WORDS. */
static int command(uint16_t id, const uint16_t *params, uint16_t at, const uint16_t *words,
        uint16_t chunk) {
	static uint16_t check[STAGE_WORDS];
	int ret = dsp_pipe_command(DSP_PIPE_CONFIG, id, params, 3, NULL, 0, NULL);

	for (unsigned tries = 0; tries < 2 && ret == -EIO; tries++) {
		cur->stats.retries++;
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
		cur->stats.slices++;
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

	/* The idle loop can enter the worker as soon as the hook lands, even
	 * on a readback-only stream. Never interpret retained RAM as a request,
	 * job or EQ pass count before the corresponding overlay is installed. */
	_Static_assert(FW89_DSP_MP3_CORE_EQ_COUNT == FW89_DSP_MP3_CORE_REQ + 4, "request words");
	hal_dsp_shared_fill(FW89_DSP_MP3_CORE_REQ - HAL_DSP_SHARED_DSP, 0, 5);
	uint16_t pending = 0;
	int rc = transfer(DSP_CMD_WRITE_DSP, FW89_DSP_MP3_CORE_PENDING, &pending, 1);
	if (rc < 0)
		return rc;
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

/* The worker and hook, then the codec's program and tables. */
static int prepare(uint32_t epoch, const struct codec *c) {
	if (jobs.epoch != epoch) {
		/* A traffic channel may have written the state (doc/hw/dsp-memory-map.md fact 26). */
		jobs.tables = NO_TABLES;
		jobs.state = false;
		jobs.epoch = epoch;
		jobs.counted = false;
	}
	if (!jobs.loaded) {
		int ret = install();
		if (ret < 0)
			return ret;
		jobs.loaded = true;
	}
	if (!c)
		return 0;
	if (!dsp_overlay_resident(c->overlay)) {
		dsp_overlay_replace(DSP_OVERLAY_NONE);
		jobs.state = false;
		for (unsigned i = 0; i < c->programs; i++) {
			const struct fw89_dsp_record *r = &c->program[i];
			int ret = dsp_write_prog(r->address, r->data, r->words);
			if (ret < 0)
				return ret;
		}
		dsp_overlay_replace(c->overlay);
	}
	enum dsp_synth id = (enum dsp_synth)(c - codecs);
	if (jobs.tables != id) {
		jobs.state = false;
		jobs.tables = NO_TABLES;
		for (unsigned i = 0; i < c->n_tables; i++) {
			const struct fw89_dsp_record *r = &c->tables[i];
			int ret = transfer(DSP_CMD_WRITE_DSP, r->address, (uint16_t *)r->data, r->words);
			if (ret < 0)
				return ret;
		}
		jobs.tables = id;
	}
	return 0;
}

/* Writes FROM, COUNT and PENDING. A rejected write is sent again only if the job isn't armed:
 * PENDING still holds it, or it has run and its completion is posted. Running it twice would
 * append its frames twice. */
static int arm(const uint16_t *control) {
	const uint16_t params[] = {SHARED, FW89_DSP_MP3_CORE_FROM, 3};
	uint16_t result[2];
	int ret = -EIO;

	for (unsigned tries = 0; tries < 3 && ret == -EIO; tries++) {
		if (tries) {
			cur->stats.retries++;
			ret = transfer(DSP_CMD_READ_DSP, FW89_DSP_MP3_CORE_PENDING, result, 2);
			if (ret < 0 && ret != -EIO)
				return ret;
			if (!ret && (result[0] == control[2] ||
			        (!result[0] && result[1] == (uint16_t)(jobs.completed + 1))))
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
		cur->stats.slices++;
	return ret;
}

/* mode MAGIC: runs the job; SILENCE: count zeros; APPEND: count words of the last job's PCM from
 * from. pcm NULL: the PCM stays on the DSP. */
static int run(uint16_t mode, uint16_t *job, size_t words, uint16_t from, uint16_t count,
        int16_t *pcm, size_t samples) {
	uint16_t control[3] = {from, count, mode};
	_Static_assert(FW89_DSP_MP3_CORE_DONE == FW89_DSP_MP3_CORE_PENDING + 1, "completion pair");
	uint16_t result[2];
	if (!jobs.counted) {
		int rc = transfer(DSP_CMD_READ_DSP, FW89_DSP_MP3_CORE_DONE, &jobs.completed, 1);
		if (rc < 0)
			return rc;
		jobs.counted = true;
	}
	int ret = mode == FW89_DSP_MP3_CORE_MAGIC ? transfer(DSP_CMD_WRITE_DSP, JOB, job, (unsigned)words)
	                                          : 0;
	if (ret < 0)
		return ret;
	while (hal_sem_timedwait(&dsp_codec_done, 0))
		; /* a late completion of another codec's command */
	uint64_t start = hal_time_us();
	ret = arm(control);
	if (ret < 0)
		return ret;
	bool done = hal_sem_timedwait(&dsp_codec_done, JOB_TIMEOUT_MS);
	ret = transfer(DSP_CMD_READ_DSP, FW89_DSP_MP3_CORE_PENDING, result, 2);
	uint32_t us = (uint32_t)(hal_time_us() - start);
	cur->stats.wait_us += us;
	if (us > cur->stats.max_slice_us)
		cur->stats.max_slice_us = us;
	if (ret < 0)
		return ret;
	/* core.asm clears PENDING and increments DONE before raising INT_TOMCU2.
	 * Accept a lost notification only with positive evidence for this job. */
	uint16_t pending = result[0], previous = jobs.completed;
	jobs.completed = result[1];
	bool advanced = result[1] == (uint16_t)(previous + 1);
	if (!done || pending)
		hal_log(HAL_LOG_WARN, "dsp: %s job irq=%u pending=%04x count=%u->%u wait=%lu us",
		        cur->name, done, pending, previous, result[1], (unsigned long)us);
	if (pending || (!done && !advanced)) {
		jobs.counted = false;
		/* Never leave a job armed for an overlay that may change. */
		pending = 0;
		transfer(DSP_CMD_WRITE_DSP, FW89_DSP_MP3_CORE_PENDING, &pending, 1);
		return -ETIMEDOUT;
	}
	if (!pcm)
		return 0;
	cur->stats.readback++;
	return transfer(DSP_CMD_READ_DSP, JOB, (uint16_t *)pcm, (unsigned)samples);
}

/* A job of codec c (MAGIC), or for direct output count zeros (SILENCE) or words of the last
 * job's PCM (APPEND). */
static int job_locked(enum dsp_synth c, uint16_t mode, uint16_t *job, size_t words, int16_t *pcm,
        size_t samples, unsigned from, unsigned count, unsigned *cookie) {
	struct codec *codec = &codecs[c];
	bool magic = mode == FW89_DSP_MP3_CORE_MAGIC;

	if (!dsp_synth_available(c) || words > codec->job_words || samples > codec->job_words ||
	        from + count > codec->job_words)
		return -ENOTSUP;
	cur = codec;
	uint64_t start = hal_time_us();
	bool claimed;
	uint32_t epoch = dsp_xram_epoch(&claimed);
	int ret = claimed ? -ENOTSUP : dsp_power_hold();
	if (ret == 0) {
		dsp_codecs_sync();
		/* Silence needs no program; the last job's PCM needs the state it left. */
		ret = prepare(epoch, mode == FW89_DSP_MP3_CORE_SILENCE ? NULL : codec);
		if (!ret && mode == FW89_DSP_MP3_CORE_APPEND && (!jobs.state || *cookie != jobs.owner))
			ret = -ENOTSUP;
		if (!ret && !magic) {
			ret = run(mode, NULL, 0, (uint16_t)from, (uint16_t)count, NULL, 0);
		} else if (!ret) {
			bool fresh = !jobs.state || !*cookie || *cookie != jobs.owner;
			if (fresh) {
				job[0] |= JOB_RESET;
				jobs.state = false;
			}
			ret = run(mode, job, words, (uint16_t)from, (uint16_t)count, pcm, samples);
			if (!ret) {
				if (fresh) {
					if (!++jobs.serial)
						++jobs.serial;
					jobs.owner = jobs.serial;
				}
				*cookie = jobs.owner;
				jobs.state = true;
			} else {
				jobs.state = false;
			}
		}
		if (ret == -EIO) {
			/* Rejected after the retries: this job only, the next starts afresh. */
			codec->stats.errors++;
			hal_log(HAL_LOG_WARN, "dsp: %s command rejected, job on the ARM", codec->name);
		} else if (ret < 0 && ret != -ENOTSUP && ret != -EBUSY) {
			codec->failed = true;
			if (ret == -ETIMEDOUT && ++codec->timeouts == 2)
				hal_log(HAL_LOG_WARN, "dsp: %s on ARM until reboot", codec->name);
			codec->stats.errors++;
			hal_log(HAL_LOG_WARN, "dsp: %s synthesis off after error %d mode=%04x words=%u "
			        "loaded=%u tables=%u", codec->name, ret, mode, (unsigned)words,
			        jobs.loaded, (unsigned)jobs.tables);
		}
		dsp_power_release();
	}
	if (ret < 0)
		codec->stats.fallback++;
	else if (magic) {
		codec->timeouts = 0;
		codec->stats.granules++;
	}
	codec->stats.busy_us += hal_time_us() - start;
	return ret;
}

static int job_run(enum dsp_synth c, uint16_t *job, size_t words, int16_t *pcm, size_t samples,
        unsigned *cookie) {
	if (!job)
		return dsp_synth_direct_ready(c) ? 0 : -ENOTSUP;
	hal_mutex_lock(&dsp_codec_lock);
	int ret = job_locked(c, FW89_DSP_MP3_CORE_MAGIC, job, words, pcm, samples, 0, 0, cookie);
	hal_mutex_unlock(&dsp_codec_lock);
	return ret;
}

int dsp_mp3_granule(uint16_t *job, size_t words, int16_t *pcm, size_t samples, unsigned *cookie) {
	return job_run(DSP_SYNTH_MP3, job, words, pcm, samples, cookie);
}

int dsp_aac_frame(uint16_t *job, size_t words, int16_t *pcm, size_t samples, unsigned *cookie) {
	return job_run(DSP_SYNTH_AAC, job, words, pcm, samples, cookie);
}

int dsp_synth_direct_job(enum dsp_synth c, uint16_t *job, size_t words, unsigned from,
        unsigned count, bool again, unsigned *cookie) {
	uint16_t mode = job      ? FW89_DSP_MP3_CORE_MAGIC
	                : again ? FW89_DSP_MP3_CORE_APPEND
	                        : FW89_DSP_MP3_CORE_SILENCE;

	hal_mutex_lock(&dsp_codec_lock);
	int ret = job_locked(c, mode, job, words, NULL, 0, from, count, cookie);
	if (!ret && job)
		codecs[c].stats.direct++;
	hal_mutex_unlock(&dsp_codec_lock);
	return ret;
}

bool dsp_synth_direct_ready(enum dsp_synth c) {
	bool claimed;

	dsp_xram_epoch(&claimed);
	return (c == DSP_SYNTHS ? dsp_codecs_ready() : dsp_synth_available(c)) && !claimed &&
	       !dsp_staging_claimed();
}

/* FLAC_RUN staged this group at JOB. Do not install a synthesis
 * overlay over the suspended FLAC decoder or reset the FIFO. */
int dsp_synth_flac_append(unsigned from, unsigned count) {
	hal_mutex_lock(&dsp_codec_lock);
	int ret = -ENOTSUP;
	if (jobs.loaded && !dsp_codecs_stale() && available() &&
	        dsp_overlay_resident(DSP_OVERLAY_FLAC) && from + count <= 480)
		ret = run(FW89_DSP_MP3_CORE_APPEND, NULL, 0, from, count, NULL, 0);
	hal_mutex_unlock(&dsp_codec_lock);
	return ret;
}

int dsp_synth_direct_poke(void) {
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

int dsp_synth_direct_poke_held(void) {
	/* The word read goes where block.asm leaves the staging words alone. */
	const uint16_t params[] = {
	        FW89_DSP_MP3_CORE_PENDING, FW89_DSP_SBC_BLOCK_SPARE - HAL_DSP_SHARED_DSP, 1};

	return command(DSP_CMD_READ_DSP, params, 0, NULL, 1);
}

/* Each enabled band has separate left/right histories and a common set of taps. */
int dsp_synth_eq(const int16_t *taps, unsigned bands) {
	uint16_t state[50] = {0}, rows[60];
	_Static_assert(FW89_DSP_MP3_CORE_CONTROL_END <= FW89_DSP_MP3_CORE_EQ_STATE &&
	               FW89_DSP_MP3_CORE_EQ_STATE + 50 <= 0x6788, "EQ history");
	if (!bands || bands > 5 || !taps)
		return -EINVAL;
	for (unsigned i = 0; i < bands * 2; i++) {
		rows[i * 6] = 0xd6db + i % 2;
		memcpy(rows + i * 6 + 1, taps + (i / 2) * 5, 5 * sizeof(*taps));
	}
	hal_mutex_lock(&dsp_codec_lock);
	bool claimed;
	uint32_t epoch = dsp_xram_epoch(&claimed);
	int ret = claimed ? -ENOTSUP : dsp_power_hold();
	if (!ret) {
		dsp_codecs_sync();
		dsp_filter_invalidate();
		const struct fw89_dsp_record *r = fw89_dsp_mp3_eq_records;
		ret = dsp_write_prog(r->address, r->data, r->words);
		if (!ret)
			ret = transfer(DSP_CMD_WRITE_DSP, FW89_DSP_MP3_CORE_EQ_STATE, state, bands * 10);
		if (!ret)
			ret = transfer(DSP_CMD_WRITE_DSP, FW89_DSP_MP3_CORE_EQ_COEFF, rows, bands * 12);
		if (!ret && (epoch != dsp_xram_epoch(&claimed) || claimed))
			ret = -ENOTSUP;
		if (!ret) {
			uint16_t count = bands * 2;
			hal_dsp_shared_write(FW89_DSP_MP3_CORE_EQ_COUNT - HAL_DSP_SHARED_DSP, &count, 1);
		}
		dsp_power_release();
	}
	hal_mutex_unlock(&dsp_codec_lock);
	return ret;
}

/* The FIFO empty, its channels and the gain the first block starts at. The codec's program and
 * tables load with its first job. */
int dsp_synth_direct_begin(unsigned channels, uint16_t gain) {
	uint16_t control[4] = {0, 0, (uint16_t)channels, gain};
	_Static_assert(FW89_DSP_MP3_CORE_CUR == FW89_DSP_MP3_CORE_WR + 3, "WR, RD, NCH, CUR");

	if (!dsp_codecs_ready())
		return -ENOTSUP;
	hal_mutex_lock(&dsp_codec_lock);
	bool claimed;
	uint32_t epoch = dsp_xram_epoch(&claimed);
	int ret = claimed ? -ENOTSUP : dsp_power_hold();
	if (ret == 0) {
		dsp_codecs_sync();
		ret = prepare(epoch, NULL);
		if (!ret)
			ret = transfer(DSP_CMD_WRITE_DSP, FW89_DSP_MP3_CORE_WR, control, 4);
		dsp_power_release();
	}
	hal_mutex_unlock(&dsp_codec_lock);
	return ret;
}

static void get_stats(enum dsp_synth c, struct dsp_synth_stats *out, bool reset) {
	if (!dsp_codecs_ready()) {
		memset(out, 0, sizeof(*out));
		return;
	}
	hal_mutex_lock(&dsp_codec_lock);
	*out = codecs[c].stats;
	if (reset)
		memset(&codecs[c].stats, 0, sizeof(codecs[c].stats));
	hal_mutex_unlock(&dsp_codec_lock);
}

bool dsp_mp3_available(void) {
	return dsp_synth_available(DSP_SYNTH_MP3);
}

bool dsp_aac_available(void) {
	return dsp_synth_available(DSP_SYNTH_AAC);
}

void dsp_mp3_get_stats(struct dsp_synth_stats *out, bool reset) {
	get_stats(DSP_SYNTH_MP3, out, reset);
}

void dsp_aac_get_stats(struct dsp_synth_stats *out, bool reset) {
	get_stats(DSP_SYNTH_AAC, out, reset);
}
