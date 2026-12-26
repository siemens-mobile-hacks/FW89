/* SPDX-License-Identifier: MIT */
/*
 * Boot, command pipes and power (doc/hw/dsp-boot.md "Sequence"; decisions D12, D23). The stream
 * is the image's own copy (tools/dsp_bundle.py), in flash images and RAM payloads alike; its
 * hash must still be one of the board overlay's `[dsp] stream_sha256` values.
 *
 * Serial lines (log), matched by test/emu/dsp_test.py:
 *   dsp: booted mask 0x0801 stream <bytes> bytes sha256 <first 8 hex digits> in <us> us
 *   dsp: refused: <reason>
 */
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/dsp.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <platform/audio_route.h>
#include <platform/dsp.h>

#include "dsp_internal.h"
#include "dsp_profile.h"
#include "stream.h"

#if __has_include(<fw89_dsp_stream.h>)
#include <fw89_dsp_stream.h>
#else
/* Configurations built without tools/dsp_bundle.py (nsh) have no stream. */
static inline const uint8_t *dsp_bundled_stream(size_t *size, uint16_t *mask, uint32_t *from) {
	(void)size;
	(void)mask;
	(void)from;
	return NULL;
}
#endif

#define PIPE_TIMEOUT_US  20000u
#define READY_TIMEOUT_MS 50u
/* READ_DSP staging words, outside the boot area and the PCM buffer. */
#define STAGING 0x300u

static const uint16_t pipe_base[DSP_PIPES] = {0x005, 0x021, 0x03D};

static struct {
	bool initialised;
	int state;
	bool powered_down;
	bool gated; /* powered down by clock gating, not PW_DOWN */
	uint16_t mask;
	uint32_t boot_us;
	struct dsp_stream stream;
	bool accepted;
	const struct dsp_personality *personality;
	hal_mutex_t pipe_lock[DSP_PIPES];
	hal_mutex_t power_lock;
	unsigned int holds; /* users that need it running: PCM output, commands in flight */
	uint16_t irq_id[DSP_PIPES]; /* the last command sent from the frame interrupt, per pipe */
	volatile uint8_t slot[DSP_PIPES]; /* SLOT_*: who owns the pipe's command words */
	uint16_t irq_reply[DSP_PIPES];    /* the interrupt's reply, kept when a thread took the slot */
	bool irq_reply_kept[DSP_PIPES];
	struct dsp_pipe_stats stats[DSP_PIPES];
	uint32_t irq_at[DSP_PIPES]; /* when the frame interrupt sent its last command (STM us) */
} dsp;

/* Hang recovery (D123). */
static struct {
	bool armed; /* booted: from then on unanswered commands count */
	volatile bool hung;
	volatile unsigned int in_row; /* commands unanswered in a row */
	volatile unsigned int missed[DSP_PIPES]; /* replies on other pipes cannot clear these */
	volatile enum dsp_restart_reason reason;
	uint32_t hangs, restarts;
	void (*fn)(void *ctx, enum dsp_restart_event event, enum dsp_restart_reason why);
	void *ctx;
} hang;

const char *dsp_restart_reason_name(enum dsp_restart_reason why) {
	static const char *const names[] = {"none", "timeouts", "interrupt command", "wake-up",
	        "PW_DOWN"};
	return (unsigned int)why < sizeof(names) / sizeof(names[0]) ? names[why] : "?";
}

void dsp_on_restart(void (*fn)(void *ctx, enum dsp_restart_event event,
                            enum dsp_restart_reason why),
        void *ctx) {
	hal_irqstate_t s = hal_irq_save();

	hang.fn = NULL;
	hang.ctx = ctx;
	hang.fn = fn;
	hal_irq_restore(s);
}

static void notify(enum dsp_restart_event event, enum dsp_restart_reason why) {
	void (*fn)(void *, enum dsp_restart_event, enum dsp_restart_reason) = hang.fn;

	if (fn)
		fn(hang.ctx, event, why);
}

/* The thread retains ownership of the configuration pipe and the staging
 * area until the whole group completes. Interrupt 2 may submit the next
 * command while active is published. */
struct codec_group {
	const uint16_t *next;
	unsigned left;
	unsigned width;
	uint16_t id;
	uint32_t sent_us;
	unsigned channels; /* FLAC_RUN only */
};

static struct codec_group *volatile active_group;
static struct {
	volatile unsigned int claims;
	volatile uint32_t epoch; /* claims made since boot */
} xram;
static struct {
	volatile unsigned int claims;
	volatile bool inside; /* a command of FW89's DSP code that uses the area is in flight */
} staging;

/* Any context, also the frame interrupt. Two lines, why and what was running, once per hang. */
static void mark_hung(enum dsp_restart_reason why, unsigned int pipe, uint16_t id, const char *wait) {
	hal_irqstate_t s = hal_irq_save();
	bool first = hang.armed && !hang.hung;

	if (first) {
		hang.hung = true;
		hang.reason = why;
		hang.hangs++;
	}
	hal_irq_restore(s);
	if (!first)
		return;
	const struct codec_group *g = active_group;

	hal_log(HAL_LOG_ERR, "dsp: hung (%s): %u unanswered in a row, last command %u on pipe %u (%s)",
	        dsp_restart_reason_name(why), hang.in_row > hang.missed[pipe] ? hang.in_row :
	                hang.missed[pipe], id, pipe, wait);
	hal_log(HAL_LOG_ERR,
	        "dsp: at the hang pcm=%d direct=%d midi=%d codec=%u holds=%u gated=%d l1 xram=%u "
	        "staging=%u",
	        dsp_pcm_running(), dsp_pcm_direct_active(), dsp_midi_running(), g ? g->id : 0u,
	        dsp.holds, dsp.gated, xram.claims, staging.claims);
	notify(DSP_EVENT_HUNG, why);
}

/* Any context. */
static void note_timeout(unsigned int pipe, uint16_t id, const char *wait) {
	hal_irqstate_t s = hal_irq_save();
	unsigned int n = ++hang.in_row;
	unsigned int missed = ++hang.missed[pipe];

	hal_irq_restore(s);
	if (n >= DSP_HANG_TIMEOUTS || missed >= DSP_HANG_TIMEOUTS)
		mark_hung(DSP_RESTART_TIMEOUTS, pipe, id, wait);
}

static void note_answer(unsigned int pipe) {
	hal_irqstate_t s = hal_irq_save();
	hang.in_row = 0;
	hang.missed[pipe] = 0;
	hal_irq_restore(s);
}

_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "stream words are sent in place");

const struct dsp_personality *dsp_current_personality(void) {
	return dsp.personality;
}

/*
 * A pipe's command words are one slot with one owner at a time, from sending the command until
 * its reply is read: a thread (pipe_lock orders the threads) or the frame interrupt (dsp_irq_*).
 * Claims are made with interrupts off. The interrupt never waits: it gets -EBUSY while a thread
 * owns the slot. Its own ownership ends when the DSP clears the flag; a thread that takes the
 * slot over keeps the interrupt's reply for dsp_irq_reply().
 */
enum { SLOT_FREE, SLOT_THREAD, SLOT_IRQ };

/* Interrupts off. */
static bool slot_claim(enum dsp_pipe pipe, uint8_t owner) {
	uint16_t flag = (uint16_t)(1u << pipe);

	if (hal_dsp_flags() & flag)
		return false;
	if (dsp.slot[pipe] == SLOT_IRQ) {
		note_answer(pipe);
		dsp.irq_reply[pipe] = hal_dsp_shared_get(pipe_base[pipe]);
		dsp.irq_reply_kept[pipe] = true;
		dsp.slot[pipe] = SLOT_FREE;
	}
	if (dsp.slot[pipe] != SLOT_FREE)
		return false;
	dsp.slot[pipe] = owner;
	if (owner == SLOT_IRQ)
		dsp.irq_reply_kept[pipe] = false;
	return true;
}

/* Waits for the slot as a thread, pipe_lock held. */
static int slot_wait(enum dsp_pipe pipe, uint32_t *retries) {
	uint64_t start = hal_time_us();

	for (;;) {
		hal_irqstate_t s = hal_irq_save();
		bool ok = slot_claim(pipe, SLOT_THREAD);

		hal_irq_restore(s);
		if (ok)
			return 0;
		if (hal_time_us() - start > PIPE_TIMEOUT_US)
			return -ETIMEDOUT;
		if (retries)
			(*retries)++;
		hal_udelay(50);
	}
}

#ifdef CONFIG_DEBUG_FEATURES
/* Like active_group, valid only from publishing the request until the
 * thread withdraws it with IRQs masked, even if the semaphore timed out. */
static struct dsp_probe *volatile active_probe;
#endif

/* A DSP that crashed clears the command flags without doing anything (doc/hw/gsm-l1-dsp.md fact 30),
 * so that every command looks refused, not unanswered. A live one acknowledges READ_DSP, here of
 * the pipe's own parameter word onto itself. The pipe is the caller's. */
static bool alive(enum dsp_pipe pipe) {
	const unsigned int base = pipe_base[pipe];
	const uint16_t flag = (uint16_t)(1u << pipe);
	const uint16_t params[] = {(uint16_t)(HAL_DSP_SHARED_DSP + base + 1), (uint16_t)(base + 1), 1};
	uint32_t start = hal_stm_us();

	hal_dsp_shared_set(base, DSP_CMD_READ_DSP);
	hal_dsp_shared_write(base + 1, params, 3);
	hal_irqstate_t s = hal_irq_save();
	hal_dsp_flags_set(flag);
	hal_dsp_signal(flag);
	hal_irq_restore(s);
	while (hal_dsp_shared_get(base) != (uint16_t)-DSP_CMD_READ_DSP)
		if (hal_stm_us() - start > PIPE_TIMEOUT_US)
			return false;
	return true;
}

/* done: a semaphore the command's handler posts at its end (FW89's long commands); the caller
 * sleeps on it before it polls the flag. */
static int pipe_send_ex(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n,
        uint16_t *out, size_t n_out, hal_sem_t *done, struct codec_group *group) {
	struct dsp_pipe_stats *st = &dsp.stats[pipe];
	unsigned int base = pipe_base[pipe];
	uint16_t flag = (uint16_t)(1u << pipe), reply;
	uint64_t start;
	int ret = 0;

	uint32_t *retries = NULL;
#ifdef CONFIG_DEBUG_FEATURES
	struct dsp_probe sample, *probe = NULL;
	unsigned epoch = dsp_profile_epoch;
	if ((epoch & 1) && pipe == DSP_PIPE_CONFIG) {
		probe = &sample;
		sample = (struct dsp_probe){.epoch = epoch, .begin = hal_stm_us()};
		retries = &sample.retries;
	}
#endif
	hal_mutex_lock(&dsp.pipe_lock[pipe]);
#ifdef CONFIG_DEBUG_FEATURES
	if (probe)
		probe->locked = hal_stm_us();
#endif
	ret = slot_wait(pipe, retries);
#ifdef CONFIG_DEBUG_FEATURES
	if (probe)
		probe->claimed = hal_stm_us();
#endif
	if (ret < 0) {
		st->timeouts++;
#ifdef CONFIG_DEBUG_FEATURES
		if (probe) {
			probe->submitted = probe->claimed;
			dsp_profile_command(id, probe, false, ret);
		}
#endif
		hal_mutex_unlock(&dsp.pipe_lock[pipe]);
		note_timeout(pipe, id, "pipe never free");
		return ret;
	}
	hal_dsp_shared_set(base, id);
	hal_dsp_shared_write(base + 1, params, n);
	/* The flag and SCU interrupt pulse form one submission. Do not let a
	 * frame IRQ interrupt the pulse, or a context switch consume the
	 * command's timeout between reading the clock and signalling the DSP. */
	hal_irqstate_t irq = hal_irq_save();
	start = hal_time_us();
	if (group) {
		group->sent_us = (uint32_t)start;
		active_group = group;
	}
#ifdef CONFIG_DEBUG_FEATURES
	if (probe && done)
		active_probe = probe;
#endif
	hal_dsp_flags_set(flag);
	hal_dsp_signal(flag);
	hal_irq_restore(irq);
#ifdef CONFIG_DEBUG_FEATURES
	if (probe)
		probe->submitted = hal_stm_us();
#endif
	bool arrived = !done || hal_sem_timedwait(done, PIPE_TIMEOUT_US / 1000u);
	bool withdraw = group != NULL;
#ifdef CONFIG_DEBUG_FEATURES
	if (probe) {
		probe->awake = hal_stm_us();
		probe->sem_timeout = !arrived;
		withdraw |= done != NULL;
	}
#else
	(void)arrived;
#endif
	if (withdraw) {
		/* Also withdraw on timeout, before the caller releases its stack. */
		irq = hal_irq_save();
		active_group = NULL;
#ifdef CONFIG_DEBUG_FEATURES
		active_probe = NULL;
#endif
		hal_irq_restore(irq);
	}
	/* A preempted decoder may wake more than one timeout after the
	 * first submission while the IRQ has just sent another command.
	 * Only time out the outstanding command. Keep whole-group stats. */
	uint32_t sent = group ? group->sent_us : (uint32_t)start;
	while (hal_dsp_flags() & flag) {
#ifdef CONFIG_DEBUG_FEATURES
		if (probe)
			probe->loops++;
#endif
		if (hal_stm_us() - sent > PIPE_TIMEOUT_US && (hal_dsp_flags() & flag)) {
			hal_dsp_flags_clear(flag);
			st->timeouts++;
			ret = -ETIMEDOUT;
			break;
		}
	}
#ifdef CONFIG_DEBUG_FEATURES
	if (probe)
		probe->ack = hal_stm_us();
#endif
	if (ret < 0) {
		note_timeout(pipe, id, "flag not cleared");
		goto out;
	}
	note_answer(pipe);
	uint32_t us = (uint32_t)(hal_time_us() - start);
	if (us > st->max_us)
		st->max_us = us;
	st->sent++;
	reply = hal_dsp_shared_get(base);
	if (reply == id && id != DSP_CMD_DCONF_JTAB) {
		/* The flag cleared while word 0 still held the ID: the DSP hadn't dispatched the
		 * command yet, and our interrupt still will (doc/hw/dsp-boot.md fact 15). Wait for
		 * its reply instead of sending anything over it. */
		uint32_t since = hal_stm_us();
		while ((reply = hal_dsp_shared_get(base)) == id && hal_stm_us() - since < PIPE_TIMEOUT_US)
			;
		st->late++;
	}
	/* DCONF_JTAB doesn't leave the acknowledgement in word 0. */
	if (id != DSP_CMD_DCONF_JTAB && reply != (uint16_t)-id) {
		st->rejected++;
		st->last_id = id;
		st->last_reply = reply;
		ret = -EIO;
		if (id != DSP_CMD_PW_DOWN && !alive(pipe))
			mark_hung(DSP_RESTART_TIMEOUTS, pipe, id, "refused, and dead");
		goto out;
	}
	if (out)
		hal_dsp_shared_read(base + 1, out, n_out);
out:
#ifdef CONFIG_DEBUG_FEATURES
	if (probe)
		dsp_profile_command(id, probe, done != NULL, ret);
#endif
	dsp.slot[pipe] = SLOT_FREE;
	hal_mutex_unlock(&dsp.pipe_lock[pipe]);
	return ret;
}

static int pipe_send(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n,
        uint16_t *out, size_t n_out) {
	return pipe_send_ex(pipe, id, params, n, out, n_out, NULL, NULL);
}

/* Callers hold the power: a hold made before the hang ends in -EIO, the next one restarts it. */
int dsp_pipe_command(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n,
        uint16_t *out, size_t n_out, hal_sem_t *done) {
	if (hang.hung)
		return -EIO;
	return pipe_send_ex(pipe, id, params, n, out, n_out, done, NULL);
}

int dsp_command_reply(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n,
        uint16_t *out, size_t n_out) {
	if ((unsigned int)pipe >= DSP_PIPES || n > DSP_PIPE_PARAMS || n_out > DSP_PIPE_PARAMS)
		return -EINVAL;
	if (!dsp.initialised)
		return -ENODEV;
	if (dsp.state < 0)
		return dsp.state;
	int ret = dsp_power_hold();
	if (ret < 0)
		return ret;
	ret = pipe_send(pipe, id, params, n, out, n_out);
	dsp_power_release();
	return ret;
}

/*
 * Interrupts off. The interrupt's command still unanswered after DSP_HANG_TIMEOUTS command
 * timeouts: layer 1 sends nothing more on the pipe meanwhile, so this is one wait, not a count.
 */
static void irq_watch(enum dsp_pipe pipe) {
	if (dsp.slot[pipe] == SLOT_IRQ && (hal_dsp_flags() & (1u << pipe)) && !dsp.powered_down &&
	        hal_stm_us() - dsp.irq_at[pipe] > DSP_HANG_TIMEOUTS * PIPE_TIMEOUT_US)
		mark_hung(DSP_RESTART_IRQ, pipe, dsp.irq_id[pipe], "interrupt's flag not cleared");
}

static int irq_send(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n) {
	unsigned int base = pipe_base[pipe];
	uint16_t flag = (uint16_t)(1u << pipe);

	if (!dsp.initialised)
		return -ENODEV;
	if (dsp.state < 0)
		return dsp.state;
	if (n > DSP_PIPE_PARAMS)
		return -EINVAL;
	if (hang.hung)
		return -EBUSY;
	hal_irqstate_t s = hal_irq_save();
	if (!slot_claim(pipe, SLOT_IRQ)) {
		irq_watch(pipe);
		hal_irq_restore(s);
		return -EBUSY;
	}
	dsp.irq_id[pipe] = id;
	dsp.irq_at[pipe] = hal_stm_us();
	hal_dsp_shared_set(base, id);
	hal_dsp_shared_write(base + 1, params, n);
	hal_dsp_flags_set(flag);
	hal_dsp_signal(flag);
	hal_irq_restore(s);
	return 0;
}

/* Busy for the interrupt: its command not answered yet, or a thread's command in the slot. */
static bool irq_pending(enum dsp_pipe pipe) {
	return dsp.slot[pipe] == SLOT_THREAD || (hal_dsp_flags() & (1u << pipe)) != 0;
}

static int irq_reply(enum dsp_pipe pipe) {
	hal_irqstate_t s = hal_irq_save();
	int ret;

	if (irq_pending(pipe))
		ret = -EBUSY;
	else if (dsp.slot[pipe] == SLOT_IRQ)
		ret = hal_dsp_shared_get(pipe_base[pipe]) == (uint16_t)-dsp.irq_id[pipe] ? 0 : -EIO;
	else
		ret = dsp.irq_reply_kept[pipe] && dsp.irq_reply[pipe] == (uint16_t)-dsp.irq_id[pipe] ? 0
		                                                                                  : -EIO;
	hal_irq_restore(s);
	return ret;
}

int dsp_irq_send(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n) {
	if ((unsigned int)pipe >= DSP_PIPES)
		return -EINVAL;
	return irq_send(pipe, id, params, n);
}

bool dsp_irq_pending(enum dsp_pipe pipe) {
	if ((unsigned int)pipe >= DSP_PIPES)
		return false;
	hal_irqstate_t s = hal_irq_save();
	irq_watch(pipe);
	bool pending = hang.hung || irq_pending(pipe);
	hal_irq_restore(s);
	return pending;
}

int dsp_irq_reply(enum dsp_pipe pipe) {
	if ((unsigned int)pipe >= DSP_PIPES)
		return -EINVAL;
	return irq_reply(pipe);
}

int dsp_command(enum dsp_pipe pipe, uint16_t id, const uint16_t *params, size_t n) {
	return dsp_command_reply(pipe, id, params, n, NULL, 0);
}

void dsp_xram_claim(void) {
	hal_irqstate_t s = hal_irq_save();

	xram.claims++;
	xram.epoch++;
	hal_irq_restore(s);
}

void dsp_xram_release(void) {
	hal_irqstate_t s = hal_irq_save();

	if (xram.claims > 0)
		xram.claims--;
	hal_irq_restore(s);
}

uint32_t dsp_xram_epoch(bool *claimed) {
	hal_irqstate_t s = hal_irq_save();
	uint32_t epoch = xram.epoch;

	*claimed = xram.claims > 0;
	hal_irq_restore(s);
	return epoch;
}

/* Interrupt 2. No locks or waits in the handler. If the stock dispatcher
 * has yet to acknowledge, wake the thread for its usual flag/reply check. */
bool dsp_codec_next(void) {
	struct codec_group *g = active_group;
	const unsigned pipe = DSP_PIPE_CONFIG;
	const uint16_t flag = 1u << pipe;
	const unsigned base = pipe_base[pipe];

#ifdef CONFIG_DEBUG_FEATURES
	struct dsp_probe *probe = active_probe;
	if (probe) {
		probe->last_irq = hal_stm_us();
		probe->irqs++;
	}
#endif
	if (!g || !g->left || hang.hung)
		return false;
	if (staging.claims || xram.claims || (hal_dsp_flags() & flag) ||
	        hal_dsp_shared_get(base) != (uint16_t)-g->id) {
#ifdef CONFIG_DEBUG_FEATURES
		if (probe)
			probe->miss++;
#endif
		return false;
	}
	if (g->id == DSP_CMD_FLAC_RUN && !dsp_flac_continue(base, g->channels, g->next[2] & 1))
		return false;
	hal_dsp_shared_set(base, g->id);
	hal_dsp_shared_write(base + 1, g->next, g->width);
	if (g->id != DSP_CMD_FLAC_RUN)
		g->next += g->width;
	g->left--;
#ifdef CONFIG_DEBUG_FEATURES
	if (probe)
		probe->chain++;
#endif
	dsp.stats[pipe].sent++;
	g->sent_us = hal_stm_us();
	hal_dsp_flags_set(flag);
	hal_dsp_signal(flag);
	return true;
}

int dsp_codec_group(uint16_t id, const uint16_t *params, unsigned width, unsigned count) {
	if (!count || !width || width > DSP_PIPE_PARAMS)
		return -EINVAL;
	if (hang.hung)
		return -EIO;
	while (hal_sem_timedwait(&dsp_codec_done, 0))
		; /* Drain any late completion after a timeout. */
	while (count) {
		if (staging.claims || xram.claims)
			return -ENOTSUP;
		struct codec_group g = {
		        .next = params + width, .left = count - 1, .width = width, .id = id};
		int ret = pipe_send_ex(DSP_PIPE_CONFIG, id, params, width, NULL, 0, &dsp_codec_done, &g);
		if (ret < 0)
			return ret;
		params = g.next;
		count = g.left;
	}
	return 0;
}

int dsp_flac_group(const uint16_t *params, uint16_t *reply, unsigned channels, unsigned *issued) {
	/* Repeat the same budget without a refill, preserving the end marker and
	 * setting the append bit. Bound the time for which the pipe stays held. */
	enum { GROUP = 8, APPEND = 2 };
	const uint16_t more[] = {params[0], 0, params[2] | APPEND};
	struct codec_group g = {.next = more, .left = GROUP - 1, .width = 3,
	        .id = DSP_CMD_FLAC_RUN, .channels = channels};
	*issued = 0;
	if (hang.hung)
		return -EIO;
	int ret = pipe_send_ex(DSP_PIPE_CONFIG, g.id, params, 3, reply, 3, &dsp_codec_done, &g);
	*issued = GROUP - g.left;
	return ret;
}

void dsp_staging_claim(void) {
	hal_irqstate_t s = hal_irq_save();

	staging.claims++;
	hal_irq_restore(s);
}

void dsp_staging_release(void) {
	hal_irqstate_t s = hal_irq_save();

	if (staging.claims > 0)
		staging.claims--;
	hal_irq_restore(s);
}

bool dsp_staging_claimed(void) {
	return staging.claims > 0;
}

bool dsp_staging_busy(void) {
	return staging.inside;
}

bool dsp_staging_enter(void) {
	hal_irqstate_t s = hal_irq_save();
	bool ok = staging.claims == 0;

	if (ok)
		staging.inside = true;
	hal_irq_restore(s);
	return ok;
}

void dsp_staging_leave(void) {
	staging.inside = false;
}

/* Debug access to the DSP's memories through STAGING, on the configuration pipe. */
#define MEM_CHUNK 0x80u

static hal_mutex_t mem_lock;

static int mem_transfer(uint16_t id, uint16_t address, uint16_t *words, size_t n) {
	int ret = 0;

	hal_mutex_lock(&mem_lock);
	for (size_t done = 0; done < n && ret == 0;) {
		uint16_t chunk = (uint16_t)(n - done < MEM_CHUNK ? n - done : MEM_CHUNK);
		uint16_t at = (uint16_t)(address + done);
		bool write = id == DSP_CMD_WRITE_DSP;
		const uint16_t params[] = {write ? STAGING : at, write ? at : STAGING, chunk};

		if (write)
			DSP_TRANSFER(id, false, hal_dsp_shared_write(STAGING, words + done, chunk));
		ret = dsp_command(DSP_PIPE_CONFIG, id, params, 3);
		if (ret == 0 && !write)
			DSP_TRANSFER(id, true, hal_dsp_shared_read(STAGING, words + done, chunk));
		done += chunk;
	}
	hal_mutex_unlock(&mem_lock);
	return ret;
}

int dsp_mem_read(bool prog, uint16_t address, uint16_t *out, size_t n) {
	return mem_transfer(prog ? DSP_CMD_READ_PROG : DSP_CMD_READ_DSP, address, out, n);
}

int dsp_mem_write(uint16_t address, const uint16_t *in, size_t n) {
	return mem_transfer(DSP_CMD_WRITE_DSP, address, (uint16_t *)in, n);
}

/* The stream answers runtime commands: READ_DSP of one word is acknowledged. Its timeouts don't
 * count towards a hang: the boot and the wake-up judge the outcome themselves. */
static int wait_ready(void) {
	const uint16_t params[] = {HAL_DSP_SHARED_DSP, STAGING, 1};
	uint64_t start = hal_time_us();
	bool armed = hang.armed;
	int ret;

	hang.armed = false;
	do {
		ret = pipe_send(DSP_PIPE_RESERVED, DSP_CMD_READ_DSP, params, 3, NULL, 0);
		if (ret == 0)
			break;
		hal_msleep(1);
	} while (hal_time_us() - start < READY_TIMEOUT_MS * 1000u);
	hang.in_row = 0;
	for (unsigned int i = 0; i < DSP_PIPES; i++)
		hang.missed[i] = 0;
	hang.armed = armed;
	return ret;
}

static int send_record(const struct dsp_record *r, void *arg) {
	(void)arg;
	return hal_dsp_boot_write((enum hal_dsp_boot)r->type, r->address,
	        (const uint16_t *)(const void *)r->data, r->count);
}

static int refuse(int err, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static int refuse(int err, const char *fmt, ...) {
	char line[160];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	hal_log(HAL_LOG_ERR, "dsp: refused: %s", line);
	dsp.state = err;
	return err;
}

/*
 * The stream is the image's own copy, bundled at build time from the user's fullflash
 * (tools/dsp_bundle.py, D12): the phone's flash is never read for it.
 */
static int locate_stream(void) {
	size_t size = 0;
	uint16_t mask = 0;
	uint32_t from = 0;
	const uint8_t *data = dsp_bundled_stream(&size, &mask, &from);

	if (!data)
		return refuse(-ENOENT, "the image carries no DSP stream for %s (no fullflash at build)",
		        fw89_board()->name);
	if (dsp_stream_at(data, size, mask, &dsp.stream) < 0 || dsp.stream.size != size)
		return refuse(
		        -EBADMSG, "the image's DSP stream (%lu bytes) is malformed", (unsigned long)size);
	dsp.stream.from = from;
	return 0;
}

static int find_stream(void) {
	if (locate_stream() < 0)
		return dsp.state;
	if (dsp_stream_check(&dsp.stream, HAL_DSP_BOOT_MAX_WORDS) < 0)
		return refuse(-EBADMSG, "stream at 0x%08lx (%lu bytes) is malformed",
		        (unsigned long)(uintptr_t)dsp.stream.data, (unsigned long)dsp.stream.size);
	if (fw89_board()->dsp_stream_hashes > 0)
		dsp.accepted = dsp_stream_accepted(
		        &dsp.stream, fw89_board()->dsp_stream_sha256, fw89_board()->dsp_stream_hashes);
	if (!dsp.accepted) {
		const uint8_t *h = dsp.stream.sha256;

		return refuse(-EACCES,
		        "stream sha256 %02x%02x%02x%02x%02x%02x%02x%02x... is not accepted for %s", h[0],
		        h[1], h[2], h[3], h[4], h[5], h[6], h[7], fw89_board()->name);
	}
	if (dsp.stream.mask != fw89_board()->dsp_rom)
		return refuse(-EACCES, "stream is for mask 0x%04x, the board has 0x%04x", dsp.stream.mask,
		        fw89_board()->dsp_rom);
	return 0;
}

static int boot(bool reset) {
	uint64_t start = hal_time_us();
	int ret;

	ret = reset ? hal_dsp_reset(&dsp.mask) : hal_dsp_start(&dsp.mask);
	if (ret < 0)
		return refuse(ret, "mask ROM doesn't answer");
	if (dsp.mask != fw89_board()->dsp_rom) {
		hal_dsp_clock(false);
		return refuse(
		        -ENODEV, "mask ROM 0x%04x, the board expects 0x%04x", dsp.mask, fw89_board()->dsp_rom);
	}
	if ((ret = dsp_stream_walk(&dsp.stream, send_record, NULL)) < 0 ||
	        (ret = hal_dsp_boot_branch(dsp.stream.branch)) < 0) {
		hal_dsp_clock(false);
		return refuse(ret, "boot record not taken (%d)", ret);
	}
	if ((ret = wait_ready()) < 0) {
		hal_dsp_clock(false);
		return refuse(ret, "stream doesn't answer after BRANCH (%d)", ret);
	}
	dsp.boot_us = (uint32_t)(hal_time_us() - start);
	return 0;
}

int dsp_init(void) {
	int ret;

	if (dsp.initialised)
		return dsp.state;
	dsp.initialised = true;
	for (unsigned int i = 0; i < DSP_PIPES; i++)
		hal_mutex_init(&dsp.pipe_lock[i]);
	hal_mutex_init(&dsp.power_lock);
	hal_mutex_init(&mem_lock);

	dsp.personality = dsp_personality(fw89_board()->dsp_personality);
	if (!dsp.personality)
		return refuse(-ENOTSUP, "no personality %s", fw89_board()->dsp_personality);
	if ((ret = find_stream()) < 0 || (ret = boot(false)) < 0)
		return ret;
	if ((ret = audio_route_init()) < 0)
		return refuse(ret, "PMIC audio set-up failed (%d)", ret);
	if ((ret = dsp_pcm_init()) < 0)
		return refuse(ret, "DSP interrupt not attached (%d)", ret);
	dsp_midi_init();
	if (dsp_flac_init() == 0)
		dsp_flac_load();
	hal_log(HAL_LOG_INFO,
	        "dsp: booted mask 0x%04x stream %lu bytes sha256 %02x%02x%02x%02x in %lu us", dsp.mask,
	        (unsigned long)dsp.stream.size, dsp.stream.sha256[0], dsp.stream.sha256[1],
	        dsp.stream.sha256[2], dsp.stream.sha256[3], (unsigned long)dsp.boot_us);
	dsp.state = 0;
	hang.armed = true;
	return 0;
}

int dsp_park(void) {
#ifdef FW89_BOARD_CPU_PMB8875
	return -ENOTSUP;
#else
	if (dsp.initialised)
		return -EBUSY;
	hal_dsp_clock(false);
	return 0;
#endif
}

/*
 * PW_DOWN is refused while the mask ROM's word D:7CA6 is negative (handler P:2B5A). The stock
 * firmware never sends it; it gates the DSP clock between jobs (doc/hw/dsp-boot.md fact 13).
 * FW89 tries PW_DOWN and falls back to the gating.
 */
#define PW_DOWN_STATE 0x7CA6u

int dsp_power_down(void) {
	int ret;

	if (!dsp.initialised || dsp.state < 0)
		return dsp.initialised ? dsp.state : -ENODEV;
	hal_mutex_lock(&dsp.power_lock);
	if (dsp.holds > 0 || dsp_pcm_running()) {
		ret = -EBUSY;
	} else if (dsp.powered_down) {
		ret = 0;
	} else if ((ret = pipe_send(DSP_PIPE_CONFIG, DSP_CMD_PW_DOWN, NULL, 0, NULL, 0)) == 0) {
		dsp.powered_down = true;
		dsp.gated = false;
		hal_dsp_clock(false);
	} else {
		const uint16_t params[] = {PW_DOWN_STATE, STAGING, 1};
		uint16_t state = 0;

		/* A DSP that doesn't answer at all hasn't refused anything. */
		if (ret == -ETIMEDOUT) {
			mark_hung(DSP_RESTART_PW_DOWN, DSP_PIPE_CONFIG, DSP_CMD_PW_DOWN, "PW_DOWN");
		} else {
			if (pipe_send(DSP_PIPE_RESERVED, DSP_CMD_READ_DSP, params, 3, NULL, 0) == 0)
				state = hal_dsp_shared_get(STAGING);
			hal_log(HAL_LOG_DEBUG,
			        "dsp: PW_DOWN refused (%d, D:%04X = 0x%04x), clock gated instead", ret,
			        PW_DOWN_STATE, state);
		}
		hal_dsp_clock(false);
		dsp.powered_down = true;
		dsp.gated = true;
		ret = 0;
	}
	hal_mutex_unlock(&dsp.power_lock);
	return ret;
}

/*
 * power_lock held. The stream booted again from its records: FAST restores only what PW_DOWN
 * saved (bsp rom/dsp/0801.md, boot record 5), and a hung DSP saved nothing. Commands that were
 * sent before the hang was marked end first (the pipe locks taken once), and none starts until
 * it is cleared: the thread gates return -EIO, the interrupt's -EBUSY.
 */
static int recover_locked(void) {
	enum dsp_restart_reason why = hang.reason;
	uint64_t start = hal_time_us();
	int ret;

	for (unsigned int i = 0; i < DSP_PIPES; i++) {
		hal_mutex_lock(&dsp.pipe_lock[i]);
		hal_mutex_unlock(&dsp.pipe_lock[i]);
	}
	hal_irqstate_t s = hal_irq_save();
	for (unsigned int i = 0; i < DSP_PIPES; i++) {
		dsp.slot[i] = SLOT_FREE;
		dsp.irq_reply_kept[i] = false;
	}
	active_group = NULL;
	hal_irq_restore(s);
	ret = boot(true);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "dsp: restart after hang (%s) failed (%d): the DSP stays off",
		        dsp_restart_reason_name(why), ret);
		return ret;
	}
	dsp.powered_down = dsp.gated = false;
	hang.in_row = 0;
	hang.restarts++;
	hang.hung = false;
	hal_log(HAL_LOG_WARN, "dsp: restarted after hang (%s) in %lu us, restart %lu",
	        dsp_restart_reason_name(why), (unsigned long)(hal_time_us() - start),
	        (unsigned long)hang.restarts);
	return 0;
}

uint32_t dsp_restart_count(void) {
	return hang.restarts;
}

/* power_lock held. *restarted: the hang recovery ran (and its outcome is ret). */
static int wake_locked(bool *restarted) {
	int ret = 0;

	*restarted = false;
	if (!hang.hung && dsp.powered_down && dsp.gated) {
		hal_dsp_clock(true);
		if ((ret = wait_ready()) < 0)
			mark_hung(DSP_RESTART_WAKE, DSP_PIPE_RESERVED, DSP_CMD_READ_DSP, "wake-up");
	}
	if (hang.hung) {
		*restarted = true;
		return recover_locked();
	}
	if (dsp.powered_down && !dsp.gated) {
		if ((ret = hal_dsp_reset(&dsp.mask)) == 0 && (ret = hal_dsp_boot_fast()) == 0 &&
		        (ret = hal_dsp_boot_branch(dsp.stream.branch)) == 0)
			ret = wait_ready();
		if (ret < 0) {
			hal_log(HAL_LOG_WARN, "dsp: wake-up failed (%d), booting again", ret);
			ret = boot(true);
		}
	}
	if (ret == 0 && dsp.powered_down && !dsp.gated)
		dsp_flac_load(); /* the stream's start code cleared FW89's P-RAM */
	if (ret == 0)
		dsp.powered_down = false;
	return ret;
}

static int wake(bool hold) {
	bool restarted;

	if (!dsp.initialised || dsp.state < 0)
		return dsp.initialised ? dsp.state : -ENODEV;
	hal_mutex_lock(&dsp.power_lock);
	int ret = wake_locked(&restarted);
	if (ret == 0 && hold)
		dsp.holds++;
	hal_mutex_unlock(&dsp.power_lock);
	if (restarted)
		notify(ret == 0 ? DSP_EVENT_RESTARTED : DSP_EVENT_DEAD, hang.reason);
	return ret;
}

int dsp_wake(void) {
	return wake(false);
}

int dsp_power_hold(void) {
	return wake(true);
}

void dsp_power_release(void) {
	hal_mutex_lock(&dsp.power_lock);
	if (dsp.holds > 0)
		dsp.holds--;
	hal_mutex_unlock(&dsp.power_lock);
}

bool dsp_l1_alone(void) {
	return dsp.holds <= 1u;
}

void dsp_get_info(struct dsp_info *info) {
	memset(info, 0, sizeof(*info));
	info->state = dsp.initialised ? dsp.state : -ENODEV;
	info->powered_down = dsp.powered_down;
	info->gated = dsp.gated;
	info->hung = hang.hung;
	info->hangs = hang.hangs;
	info->restarts = hang.restarts;
	info->reason = hang.reason;
	info->mask = dsp.mask;
	info->stream_mask = dsp.stream.mask;
	info->stream_bytes = (uint32_t)dsp.stream.size;
	info->stream_from = dsp.stream.from;
	info->records = dsp.stream.records;
	info->words = dsp.stream.words;
	memcpy(info->sha256, dsp.stream.sha256, sizeof(info->sha256));
	info->sha256_accepted = dsp.accepted;
	info->boot_us = dsp.boot_us;
	info->personality = dsp.personality ? dsp.personality->name : "none";
#ifdef FW89_RAMBOOT
	/* RAM-boot images start at the lowest audible step (D38). */
	info->volume = dsp.personality ? AUDIO_VOLUME_MUTE + 1 : AUDIO_VOLUME_MUTE;
#else
	info->volume = dsp.personality ? dsp.personality->volume : AUDIO_VOLUME_MUTE;
#endif
	memcpy(info->pipes, dsp.stats, sizeof(info->pipes));
	dsp_pcm_stats(&info->pcm);
}

int dsp_check(void) {
	const uint16_t params[] = {HAL_DSP_SHARED_DSP, STAGING, 1};
	uint32_t restarts = dsp_restart_count();
	int ret = -ETIMEDOUT;

	for (unsigned int i = 0; i < DSP_HANG_TIMEOUTS && ret == -ETIMEDOUT && !hang.hung; i++)
		ret = dsp_command(DSP_PIPE_RESERVED, DSP_CMD_READ_DSP, params, 3);
	if (hang.hung && (ret = dsp_power_hold()) == 0)
		dsp_power_release();
	/* Another user may have restarted it since the command failed. */
	return ret < 0 && !hang.hung && dsp_restart_count() != restarts ? 0 : ret;
}

#ifdef CONFIG_DEBUG_FEATURES
/* The idle loop's first words (doc/hw/dsp-boot.md fact 26), which the stream's records restore. */
#define IDLE_LOOP 0x00C6u

int dsp_debug_hang(void) {
	/* dint; brr P:00C6 (dsp/tools/dspasm.py): no interrupt, so no command or block request, is
	 * served again, wherever the loop or the MP3 worker returns to. */
	static const uint16_t loop[] = {0x43C0, 0x57E0};
	const uint16_t params[] = {STAGING, IDLE_LOOP, 2};

	/* Through the manager's own words: layer 1's packet channel may hold FW89's staging area. */
	hal_mutex_lock(&mem_lock);
	hal_dsp_shared_write(STAGING, loop, 2);
	int ret = dsp_command(DSP_PIPE_CONFIG, DSP_CMD_WRITE_PROG, params, 3);
	hal_mutex_unlock(&mem_lock);
	hal_log(HAL_LOG_WARN, "dsp: debug hang: P:%04X = dint; brr P:%04X (%d)", IDLE_LOOP, IDLE_LOOP,
	        ret);
	return ret;
}
#endif
