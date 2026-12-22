/* SPDX-License-Identifier: MIT */
/*
 * FW89's FLAC decoder on the DSP (doc/audiod-decoders.md "FLAC on the DSP"): its code
 * (dsp/flac/flac.asm, generated into dsp_flac_code.h by dsp/flac/gen.py) is loaded with
 * WRITE_PROG after each boot, and each frame goes through the configuration pipe:
 *   WRITE_DSP  the frame's first words as big-endian words, through shared IN, into the window
 *              at D:FRAME (layer 1's DSP code leaves too little XRAM for a whole frame)
 *   53 FLAC_FRAME
 *   54 FLAC_RUN until the frame is done, refilling the window from shared IN as needed.
 *              Each group of commands leaves its PCM in shared OUT.
 * FLAC_RUN raises the DSP-to-ARM line 2 at its end, so the caller sleeps while the DSP decodes.
 * One frame at a time (dsp_codec_lock), with a power hold.
 *
 * A frame the DSP refuses (-ENOTSUP) or finds broken (-EBADMSG) goes to the ARM decoder; any other
 * error turns the DSP decoder off until the next boot of the DSP. So does a frame met by a claim
 * of the staging words (dsp_staging_claim(): the packet channel), and a load the claim holds off
 * is done before the next frame after it.
 *
 * Serial lines (log):
 *   dsp: flac code loaded, <words> words at P:<address>
 *   dsp: flac code not loaded (<errno>)
 *   dsp: flac decoder off after error <errno>
 */
#include <errno.h>
#include <string.h>

#include <hal/dsp.h>
#include <hal/os.h>
#include <platform/dsp.h>

#include "dsp_flac_code.h"
#include "dsp_mp3_code.h"
#include "dsp_internal.h"
#include "dsp_profile.h"

/* Shared RAM between the boot records and the PCM buffer (doc/hw/dsp-memory-map.md facts 13-17):
 * OUT (a group's PCM) and IN (staging for WRITE_DSP and WRITE_PROG) share it. Read the PCM
 * before staging any new input. Both end below layer 1's PDCH timeslot words
 * (doc/hw/gsm-l1-dsp.md facts 18, 23), but the packet channel's records lie inside (facts 38, 41;
 * doc/hw/dsp-memory-map.md fact 28): each command that uses them runs between
 * dsp_staging_enter() and dsp_staging_leave(). */
#define OUT         (FW89_DSP_FLAC_OUT - HAL_DSP_SHARED_DSP)
#define OUT_WORDS   IN_WORDS
#define IN          OUT
#define IN_WORDS    0x1E0u
#define L1_WORDS    0x56Au
/* The window's words; the reader may look two words past the last. */
#define WINDOW      (FW89_DSP_FLAC_FRAME_END - FW89_DSP_FLAC_FRAME - 4u)
#define DIRECT_WINDOW (FW89_DSP_MP3_CORE_FIFO_A - FW89_DSP_FLAC_FRAME - 4u)
_Static_assert(DIRECT_WINDOW >= 4u * IN_WORDS && DIRECT_WINDOW <= WINDOW,
        "the direct window must leave both FIFO segments untouched");
#define IRQ_LINE    2u
/* Samples per FLAC_RUN, below the code's BUDGET_MAX: with 128 the stock player on the headset's
 * 32 kHz graph replayed stale halves of its ring (doc/hw/dsp-boot.md fact 16). */
#define SLICE 64u
_Static_assert(SLICE <= FW89_DSP_FLAC_BUDGET_MAX, "the DSP clamps the budget to BUDGET_MAX");

_Static_assert(SLICE <= FW89_DSP_FLAC_APPEND_BUDGET, "continuation budget");
_Static_assert(FW89_DSP_FLAC_APPEND_LIMIT + 2u * (FW89_DSP_FLAC_APPEND_BUDGET + 32u) <= OUT_WORDS,
        "leave room for a stereo slice including warm-up samples");
_Static_assert(OUT + OUT_WORDS <= DSP_PCM_BUFFER, "a group's PCM ends before the PCM buffer");
_Static_assert(IN + IN_WORDS <= L1_WORDS, "IN ends before layer 1's words");
_Static_assert(OUT + OUT_WORDS <= L1_WORDS, "OUT ends before layer 1's words");
_Static_assert(WINDOW >= 4u * IN_WORDS, "a slice reads far less than the window holds");
enum { RUN_MORE, RUN_DONE, RUN_ERROR };

hal_mutex_t dsp_codec_lock;
hal_sem_t dsp_codec_done;

static struct {
	bool init;
	bool loaded;
	bool load_held; /* staging claimed, or another program now occupies the overlay */
	struct dsp_flac_stats stats;
} flac;

static void run_done(int irq, void *arg) {
	(void)irq;
	(void)arg;
	if (!dsp_codec_next())
		hal_sem_post(&dsp_codec_done);
}

int dsp_flac_init(void) {
	const struct dsp_personality *p = dsp_current_personality();

	if (!p || (!p->fw89_code && !p->synthesis_only))
		return -ENOTSUP;
	hal_mutex_init(&dsp_codec_lock);
	hal_sem_init(&dsp_codec_done, 0);
	int ret = hal_dsp_irq_attach(IRQ_LINE, run_done, NULL);
	if (ret < 0) {
		hal_log(HAL_LOG_WARN, "dsp: flac code not loaded (%d)", ret);
		return ret;
	}
	flac.init = true;
	return 0;
}

int dsp_write_prog(uint16_t address, const uint16_t *data, size_t n) {
	for (size_t done = 0; done < n;) {
		size_t chunk = n - done < IN_WORDS ? n - done : IN_WORDS;
		const uint16_t params[] = {IN, (uint16_t)(address + done), (uint16_t)chunk};

		if (!dsp_staging_enter())
			return -EBUSY;
		DSP_TRANSFER(DSP_CMD_WRITE_PROG, false, hal_dsp_shared_write(IN, data + done, chunk));
		int ret = dsp_pipe_command(DSP_PIPE_CONFIG, DSP_CMD_WRITE_PROG, params, 3, NULL, 0, NULL);
		dsp_staging_leave();
		if (ret < 0)
			return ret;
		done += chunk;
	}
	return 0;
}

static enum dsp_overlay overlay;

bool dsp_overlay_resident(enum dsp_overlay id) {
	return overlay == id;
}

void dsp_overlay_replace(enum dsp_overlay id) {
	if (overlay == DSP_OVERLAY_FLAC && id != overlay && flac.loaded) {
		flac.loaded = false;
		flac.load_held = true;
	}
	overlay = id;
}

/* Loading FLAC after a different codec must not reset unrelated drivers or
 * clear their transport errors. Only a real DSP boot invalidates all code. */
static void load_program(void) {
	unsigned int words = 0;
	int ret = 0;

	dsp_overlay_replace(DSP_OVERLAY_NONE);
	flac.loaded = false;
	flac.load_held = false;
	/* Code first, routes last: no route points at code that isn't there yet. */
	for (int routes = 0; routes < 2 && ret == 0; routes++) {
		for (size_t i = 0; i < FW89_DSP_FLAC_RECORDS && ret == 0; i++) {
			const struct fw89_dsp_record *r = &fw89_dsp_flac_records[i];

			if (r->kind != 0 || r->route != (routes == 1))
				continue;
			ret = dsp_write_prog(r->address, r->data, r->words);
			words += r->words;
		}
	}
	if (ret == -EBUSY) {
		flac.load_held = true;
		return;
	}
	if (ret < 0) {
		hal_log(HAL_LOG_WARN, "dsp: flac code not loaded (%d)", ret);
		return;
	}
	dsp_overlay_replace(DSP_OVERLAY_FLAC);
	flac.loaded = true;
	hal_log(HAL_LOG_INFO, "dsp: flac code loaded, %u words at P:%04X", words,
	        (unsigned int)FW89_DSP_FLAC_FW89_CODE);
}

static uint32_t codec_restarts;

bool dsp_codecs_stale(void) {
	return codec_restarts != dsp_restart_count();
}

void dsp_codecs_sync(void) {
	if (!dsp_codecs_stale())
		return;
	codec_restarts = dsp_restart_count();
	dsp_overlay_replace(DSP_OVERLAY_NONE);
	dsp_synth_invalidate(true);
	dsp_fir_reset();
	flac.loaded = false;
	flac.load_held = dsp_current_personality()->fw89_code;
}

void dsp_flac_load(void) {
	if (!flac.init)
		return;
	dsp_overlay_replace(DSP_OVERLAY_NONE);
	dsp_synth_invalidate(true);
	dsp_fir_reset();
	if (dsp_current_personality()->fw89_code)
		load_program();
}

long dsp_flac_check_code(void) {
	/* Only the debug readback needs a buffer. Keep it off the playback path. */
	enum { CHUNK = 32 };
	uint16_t words[CHUNK];
	long differ = 0;

	if (!flac.init || !dsp_current_personality()->fw89_code)
		return -ENOTSUP;
	hal_mutex_lock(&dsp_codec_lock);
	if (!dsp_overlay_resident(DSP_OVERLAY_FLAC))
		differ = -EBUSY;
	for (size_t i = 0; i < FW89_DSP_FLAC_RECORDS && differ >= 0; i++) {
		const struct fw89_dsp_record *r = &fw89_dsp_flac_records[i];

		if (r->kind != 0)
			continue;
		for (size_t at = 0; at < r->words && differ >= 0; at += CHUNK) {
			size_t n = r->words - at < CHUNK ? r->words - at : CHUNK;
			int ret = dsp_mem_read(true, (uint16_t)(r->address + at), words, n);

			if (ret < 0) {
				differ = ret;
				break;
			}
			for (size_t k = 0; k < n; k++)
				differ += words[k] != r->data[at + k];
		}
	}
	hal_mutex_unlock(&dsp_codec_lock);
	return differ;
}

bool dsp_codecs_ready(void) {
	return flac.init;
}

bool dsp_flac_available(void) {
	return flac.init && (flac.loaded || flac.load_held || dsp_codecs_stale());
}

/* Frame words [at, at + n) as big-endian words into shared IN. */
static void stage(const struct dsp_flac_frame *f, uint32_t at, uint32_t n) {
	uint32_t bytes = f->len - 2 * at;
	hal_dsp_shared_write_be(IN, f->data + 2 * at, bytes < 2 * n ? bytes : 2 * n);
}

/* The frame's first WINDOW words into D:FRAME, and FLAC_FRAME; *sent: the words sent. */
static int send_frame(const struct dsp_flac_frame *f, uint32_t *sent, unsigned window) {
	uint32_t total = (f->len + 1u) / 2u, first = total < window ? total : window;

	for (uint32_t at = 0; at < first;) {
		uint32_t n = first - at < IN_WORDS ? first - at : IN_WORDS;

		if (!dsp_staging_enter())
			return -ENOTSUP;
		DSP_TRANSFER(DSP_CMD_WRITE_DSP, false, stage(f, at, n));
		const uint16_t params[] = {IN, (uint16_t)(FW89_DSP_FLAC_FRAME + at), (uint16_t)n};
		int ret = dsp_pipe_command(DSP_PIPE_CONFIG, DSP_CMD_WRITE_DSP, params, 3, NULL, 0, NULL);
		dsp_staging_leave();
		if (ret < 0)
			return ret;
		at += n;
	}
	*sent = first;
	const uint16_t params[] = {f->assignment, f->bps, f->header_len, (uint16_t)f->len,
	        f->blocksize, (uint16_t)first};
	int ret = dsp_pipe_command(DSP_PIPE_CONFIG, DSP_CMD_FLAC_FRAME, params, 6, NULL, 0, NULL);
	return ret == -EIO ? -ENOTSUP : ret; /* rejected: a channel assignment it doesn't take */
}

/* Interrupt 2, after acknowledgement. Leave refills and draining OUT to the
 * thread. Only allow a continuation with room for a full stereo slice. */
bool dsp_flac_continue(unsigned base, unsigned channels, bool last) {
	if (hal_dsp_shared_get(base + 1) != RUN_MORE)
		return false;
	if (hal_dsp_shared_get(base + 2) * channels > FW89_DSP_FLAC_APPEND_LIMIT)
		return false;
	int unread = (int16_t)hal_dsp_shared_get(base + 3);
	return unread <= (int)WINDOW && (last || unread >= (int)IN_WORDS);
}

/* A FLAC_RUN tops the window up with the next words (up to IN_WORDS) once fewer than IN_WORDS,
 * more than a slice reads, are unread: the DSP moves the unread words down before it appends, and
 * a short move keeps the command short (doc/hw/dsp-boot.md fact 16). */
struct direct_output {
	dsp_flac_sink sink;
	void *ctx;
	unsigned skip;
	uint32_t epoch;
};

static long run(const struct dsp_flac_frame *f, int16_t *pcm, uint32_t sent,
        struct direct_output *direct) {
	uint32_t total = (f->len + 1u) / 2u, unread = sent, got = 0;

	for (;;) {
		uint32_t n = unread < IN_WORDS ? total - sent : 0;
		uint16_t reply[3];
		uint64_t t0 = hal_time_us();

		if (n > IN_WORDS)
			n = IN_WORDS;
		if (!dsp_staging_enter())
			return -ENOTSUP;
		if (n)
			DSP_TRANSFER(DSP_CMD_FLAC_RUN, false, stage(f, sent, n));
		sent += n;
		const uint16_t params[] = {SLICE, (uint16_t)n, sent == total};
		while (hal_sem_timedwait(&dsp_codec_done, 0))
			; /* posts of earlier commands that timed out */
		unsigned issued;
		int ret = dsp_flac_group(params, reply, f->channels, &issued);
		uint32_t us = (uint32_t)(hal_time_us() - t0);

		flac.stats.slices += issued;
		flac.stats.wait_us += us;
		if (us > flac.stats.max_slice_us)
			flac.stats.max_slice_us = us;
		if (ret == 0 && reply[0] == RUN_ERROR)
			ret = -EBADMSG;
		else if (ret == 0 && (reply[0] > RUN_ERROR || got + reply[1] > f->blocksize ||
		                              reply[1] * f->channels > OUT_WORDS))
			ret = -EIO;
		if (!ret && direct && reply[1]) {
			/* Copy on the DSP before the worker's control words reuse
			 * the shared staging area. No samples cross to the ARM. */
			const uint16_t copy[] = {OUT, FW89_DSP_MP3_CORE_JOB, reply[1] * f->channels};
			ret = dsp_pipe_command(DSP_PIPE_CONFIG, DSP_CMD_WRITE_DSP, copy, 3, NULL, 0, NULL);
		} else if (!ret && !direct)
			DSP_TRANSFER(DSP_CMD_FLAC_RUN, true,
			        hal_dsp_shared_read(OUT, (uint16_t *)(void *)(pcm + got * f->channels),
			                (size_t)reply[1] * f->channels));
		dsp_staging_leave();
		if (ret < 0)
			return ret;
		if (direct && reply[1]) {
			unsigned skip = direct->skip < reply[1] ? direct->skip : reply[1];
			direct->skip -= skip;
			if (skip != reply[1]) {
				/* The sink can wait for a PCM IRQ or run SBC. Both need
				 * the codec lock. Recheck ownership before resuming. */
				hal_mutex_unlock(&dsp_codec_lock);
				ret = direct->sink(direct->ctx, skip, reply[1] - skip);
				hal_mutex_lock(&dsp_codec_lock);
				bool claimed;
				if (ret || dsp_codecs_stale() || !flac.loaded ||
				        dsp_xram_epoch(&claimed) != direct->epoch || claimed)
					return -ENOTSUP;
			}
		}
		got += reply[1];
		/* the reader may stand a word past the frame's end */
		unread = (int16_t)reply[2] > 0 ? reply[2] : 0;
		if (unread > WINDOW)
			return -EIO;
		if (reply[0] == RUN_DONE)
			return got == f->blocksize ? (long)got : -EIO;
	}
}

static long decode(const struct dsp_flac_frame *f, int16_t *pcm, struct direct_output *direct) {
	long ret;

	if (!flac.init || !dsp_current_personality()->fw89_code)
		return -ENOTSUP;
	if (f->len > DSP_FLAC_MAX_FRAME || f->len < 4u || f->blocksize == 0 || f->channels < 1 ||
	        f->channels > 2 || f->bps < 4 || f->bps > 16 || f->header_len >= f->len) {
		flac.stats.refused++;
		return -ENOTSUP;
	}
	hal_mutex_lock(&dsp_codec_lock);
	uint64_t t0 = hal_time_us();
	uint32_t sent = 0;
	bool claimed;
	uint32_t epoch = dsp_xram_epoch(&claimed);

	/* Direct output's FIFO is in FLAC's XRAM (doc/mp3-dsp.md). */
	if (direct)
		direct->epoch = epoch;
	ret = claimed || (dsp_pcm_direct_active() && !direct) ? -ENOTSUP : dsp_power_hold();
	if (ret == 0) {
		dsp_codecs_sync();
		dsp_synth_invalidate(false);
		if (!flac.loaded && flac.load_held)
			load_program();
		if (!flac.loaded)
			ret = flac.load_held ? -ENOTSUP : -ENODEV;
		else if ((ret = send_frame(f, &sent, direct ? DIRECT_WINDOW : WINDOW)) == 0)
			ret = run(f, pcm, sent, direct);
		dsp_power_release();
		/* Stock work in our XRAM began meanwhile: whatever came back may be wrong. */
		if (dsp_xram_epoch(&claimed) != epoch || claimed)
			ret = -ENOTSUP;
	}
	if (ret < 0 && ret != -ENOTSUP && ret != -EBADMSG && ret != -ENODEV) {
		/* The DSP didn't answer as it should: leave the rest to the ARM decoder. */
		flac.loaded = false;
		hal_log(HAL_LOG_WARN, "dsp: flac decoder off after error %ld", ret);
	}
	flac.stats.busy_us += hal_time_us() - t0;
	if (ret < 0) {
		flac.stats.refused++;
	} else {
		flac.stats.frames++;
		if (direct)
			flac.stats.direct++;
		flac.stats.samples += (uint64_t)ret * f->channels;
	}
	hal_mutex_unlock(&dsp_codec_lock);
	return ret;
}

long dsp_flac_decode(const struct dsp_flac_frame *f, int16_t *pcm) {
	return decode(f, pcm, NULL);
}

long dsp_flac_direct(const struct dsp_flac_frame *f, unsigned skip, dsp_flac_sink sink, void *ctx) {
	struct direct_output direct = {.sink = sink, .ctx = ctx, .skip = skip};
	if (!sink || skip >= f->blocksize || !dsp_pcm_direct_active())
		return -EINVAL;
	return decode(f, NULL, &direct);
}

void dsp_flac_get_stats(struct dsp_flac_stats *out, bool reset) {
	if (!flac.init) {
		memset(out, 0, sizeof(*out));
		return;
	}
	hal_mutex_lock(&dsp_codec_lock);
	*out = flac.stats;
	if (reset)
		memset(&flac.stats, 0, sizeof(flac.stats));
	hal_mutex_unlock(&dsp_codec_lock);
}
